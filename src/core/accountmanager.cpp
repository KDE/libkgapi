/*
    SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "accountmanager.h"
#include "accountstorage_p.h"
#include "authjob.h"
#include "debug.h"

#include <QDateTime>
#include <QHash>
#include <QPointer>
#include <QQueue>
#include <QTimer>

#include <functional>
#include <utility>

namespace KGAPI2
{

AccountManager *AccountManager::sInstance = nullptr;

class AccountPromise::Private
{
public:
    Private(AccountPromise *q)
        : q(q)

    {
    }

    void setError(const QString &error)
    {
        this->error = error;
        emitFinished();
    }

    void setAccount(const AccountPtr &account)
    {
        this->account = account;
        emitFinished();
    }

    void setRunning()
    {
        mRunning = true;
    }

    bool isRunning() const
    {
        return mRunning;
    }

    bool isFinished() const
    {
        return mFinished;
    }

    void cancel()
    {
        if (mFinished) {
            return;
        }
        mFinished = true;
        if (job) {
            job->disconnect();
            job->deleteLater();
        }
        error = tr("Authentication was canceled");
        // Not delayed, so that the account can be requested again right away
        Q_EMIT q->finished(q);
        q->deleteLater();
    }

    QString error;
    AccountPtr account;
    QPointer<AuthJob> job;
    std::function<void()> release;

private:
    void emitFinished()
    {
        mFinished = true;
        QTimer::singleShot(0, q, [this]() {
            Q_EMIT q->finished(q);
            q->deleteLater();
        });
    }

    bool mRunning = false;
    bool mFinished = false;
    AccountPromise *const q;
};

class AccountManager::Private
{
public:
    Private(AccountManager *q)
        : q(q)
    {
    }

    void updateAccount(AccountPromise *promise, const QString &apiKey, const QString &apiSecret, const AccountPtr &account, const QList<QUrl> &requestedScopes)
    {
        if (!requestedScopes.isEmpty()) {
            auto currentScopes = account->scopes();
            for (const auto &requestedScope : requestedScopes) {
                if (!currentScopes.contains(requestedScope)) {
                    currentScopes.push_back(requestedScope);
                }
            }
            if (currentScopes != account->scopes()) {
                account->setScopes(currentScopes);
            }
        }
        auto job = new AuthJob(account, apiKey, apiSecret);
        promise->d->job = job;
        job->setUsername(account->accountName());
        connect(job, &AuthJob::finished, q, [this, job, apiKey, apiSecret, promise]() {
            job->deleteLater();
            const bool reauthenticate = job->error() == InvalidGrant;
            if (job->error() != KGAPI2::NoError && !reauthenticate) {
                promise->d->setError(job->errorString());
                return;
            }

            const auto account = job->account();
            if (reauthenticate) {
                account->setAccessToken({});
                account->setRefreshToken({});
                account->setExpireDateTime({});
            }
            // Cancellation must not let the next request overtake a pending write.
            const auto release = std::exchange(promise->d->release, {});
            store()->writeAccount(apiKey, account, [this, promise = QPointer(promise), apiKey, apiSecret, account, reauthenticate, release](bool success) {
                if (!promise || promise->d->isFinished()) {
                    release();
                    return;
                }
                promise->d->release = release;
                if (!success) {
                    promise->d->setError(reauthenticate ? tr("Failed to clear the expired credentials") : tr("Failed to save account credentials"));
                    return;
                }
                if (reauthenticate) {
                    updateAccount(promise, apiKey, apiSecret, account, {});
                    return;
                }
                promise->d->setAccount(account);
            });
        });
    }

    void createAccount(AccountPromise *promise, const QString &apiKey, const QString &apiSecret, const QString &accountName, const QList<QUrl> &scopes)
    {
        const auto account = AccountPtr::create(accountName, QString{}, QString{}, scopes);
        updateAccount(promise, apiKey, apiSecret, account, {});
    }

    bool compareScopes(const QList<QUrl> &currentScopes, const QList<QUrl> &requestedScopes) const
    {
        for (const auto &scope : std::as_const(requestedScopes)) {
            if (!currentScopes.contains(scope)) {
                return false;
            }
        }
        return true;
    }

    AccountStorage *store()
    {
        if (!mStore) {
            mStore = AccountStorageFactory::instance()->create();
            mStore->setParent(q);
        }
        return mStore;
    }

    using AccountKey = std::pair<QString, QString>;
    using Operation = std::function<void()>;

    // A scope change spans multiple storage jobs. Keep the whole operation ordered.
    void enqueue(const AccountKey &key, const Operation &operation)
    {
        if (auto it = mQueues.find(key); it != mQueues.end()) {
            it->enqueue(operation);
            return;
        }
        mQueues.insert(key, {});
        operation();
    }

    void advance(const AccountKey &key)
    {
        auto it = mQueues.find(key);
        if (it->isEmpty()) {
            mQueues.erase(it);
        } else {
            const auto next = it->dequeue();
            QTimer::singleShot(0, q, next);
        }
    }

    void scheduleRead(const AccountKey &key, AccountPromise *promise, const std::function<void(const AccountPtr &)> &callback)
    {
        promise->d->setRunning();
        connect(promise, &AccountPromise::finished, q, [promise]() {
            if (promise->d->release) {
                promise->d->release();
            }
        });

        enqueue(key, [this, key, promise = QPointer(promise), callback]() {
            // Give the caller a chance to connect to the promise before starting.
            QTimer::singleShot(0, q, [this, key, promise, callback]() {
                if (!promise || promise->d->isFinished()) {
                    advance(key);
                    return;
                }
                promise->d->release = [this, key]() {
                    advance(key);
                };
                store()->readAccount(key.first, key.second, [promise, callback](bool success, const AccountPtr &account) {
                    if (!promise || promise->d->isFinished()) {
                        return;
                    }
                    if (!success) {
                        promise->d->setError(tr("Failed to read account store"));
                        return;
                    }
                    callback(account);
                });
            });
        });
    }

    void enqueueRemoval(const AccountKey &key, const Operation &operation)
    {
        // Requests after a removal must not share a promise with earlier requests.
        mPendingPromises.remove(key);
        enqueue(key, operation);
    }

    AccountPromise *createPromise(const QString &apiKey, const QString &accountName)
    {
        const AccountKey key{apiKey, accountName};
        auto promise = mPendingPromises.value(key, nullptr);
        if (!promise) {
            promise = new AccountPromise(q);
            QObject::connect(promise, &AccountPromise::finished, q, [key, this, promise]() {
                if (mPendingPromises.value(key) == promise) {
                    mPendingPromises.remove(key);
                }
            });
            mPendingPromises.insert(key, promise);
        }
        return promise;
    }

private:
    AccountStorage *mStore = nullptr;
    QHash<AccountKey, AccountPromise *> mPendingPromises;
    QHash<AccountKey, QQueue<Operation>> mQueues;

    AccountManager *const q;
};

}

using namespace KGAPI2;

AccountPromise::AccountPromise(QObject *parent)
    : QObject(parent)
    , d(new Private(this))
{
}

AccountPromise::~AccountPromise()
{
}

AccountPtr AccountPromise::account() const
{
    return d->account;
}

bool AccountPromise::hasError() const
{
    return !d->error.isNull();
}

QString AccountPromise::errorText() const
{
    return d->error;
}

void AccountPromise::cancel()
{
    d->cancel();
}

AccountManager::AccountManager(QObject *parent)
    : QObject(parent)
    , d(new Private(this))
{
}

AccountManager::~AccountManager()
{
}

AccountManager *AccountManager::instance()
{
    if (!sInstance) {
        sInstance = new AccountManager;
    }
    return sInstance;
}

AccountPromise *AccountManager::getAccount(const QString &apiKey, const QString &apiSecret, const QString &accountName, const QList<QUrl> &scopes)
{
    auto promise = d->createPromise(apiKey, accountName);
    if (!promise->d->isRunning()) {
        d->scheduleRead({apiKey, accountName}, promise, [this, promise, apiKey, apiSecret, accountName, scopes](const AccountPtr &account) {
            if (!account) {
                d->createAccount(promise, apiKey, apiSecret, accountName, scopes);
                return;
            }
            if (!d->compareScopes(account->scopes(), scopes)) {
                // Google requires a new token when the requested scopes change.
                account->setAccessToken({});
                account->setRefreshToken({});
                account->setExpireDateTime({});
            } else if (account->expireDateTime() > QDateTime::currentDateTime()) {
                promise->d->setAccount(account);
                return;
            }
            d->updateAccount(promise, apiKey, apiSecret, account, scopes);
        });
    }
    return promise;
}

AccountPromise *AccountManager::refreshTokens(const QString &apiKey, const QString &apiSecret, const QString &accountName)
{
    auto promise = d->createPromise(apiKey, accountName);
    if (!promise->d->isRunning()) {
        d->scheduleRead({apiKey, accountName}, promise, [this, promise, apiKey, apiSecret](const AccountPtr &account) {
            if (!account) {
                promise->d->setAccount({});
            } else {
                d->updateAccount(promise, apiKey, apiSecret, account, {});
            }
        });
    }
    return promise;
}

AccountPromise *AccountManager::findAccount(const QString &apiKey, const QString &accountName, const QList<QUrl> &scopes)
{
    auto promise = new AccountPromise(this);
    d->scheduleRead({apiKey, accountName}, promise, [this, promise, scopes](const AccountPtr &account) {
        promise->d->setAccount(account && d->compareScopes(account->scopes(), scopes) ? account : AccountPtr{});
    });
    return promise;
}

void AccountManager::removeScopes(const QString &apiKey, const QString &accountName, const QList<QUrl> &removedScopes)
{
    const Private::AccountKey key{apiKey, accountName};
    d->enqueueRemoval(key, [this, key, removedScopes]() {
        d->store()->readAccount(key.first, key.second, [this, key, removedScopes](bool success, const AccountPtr &account) {
            if (!success || !account) {
                d->advance(key);
                return;
            }

            const auto done = [this, key](bool saved) {
                if (!saved) {
                    qCWarning(KGAPIDebug, "Failed to save reduced account scopes");
                }
                d->advance(key);
            };
            for (const auto &scope : removedScopes) {
                account->removeScope(scope);
            }
            if (account->scopes().isEmpty()) {
                d->store()->removeAccount(key.first, key.second, done);
            } else {
                // Google requires a new token when the requested scopes change.
                account->setAccessToken({});
                account->setRefreshToken({});
                account->setExpireDateTime({});
                d->store()->writeAccount(key.first, account, done);
            }
        });
    });
}

#include "moc_accountmanager.cpp"
