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
#include <QTimer>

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
            store()->writeAccount(apiKey, account, [this, promise = QPointer(promise), apiKey, apiSecret, account, reauthenticate](bool success) {
                if (!promise || promise->d->isFinished()) {
                    return;
                }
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

    AccountPromise *createPromise(const QString &apiKey, const QString &accountName)
    {
        const QString key = apiKey + accountName;
        auto promise = mPendingPromises.value(key, nullptr);
        if (!promise) {
            promise = new AccountPromise(q);
            QObject::connect(promise, &AccountPromise::finished, q, [key, this]() {
                mPendingPromises.remove(key);
            });
            mPendingPromises.insert(key, promise);
        }
        return promise;
    }

private:
    AccountStorage *mStore = nullptr;
    QHash<QString, AccountPromise *> mPendingPromises;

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
        // Start the process asynchronously so that caller has a chance to connect
        // to AccountPromise signals.
        QTimer::singleShot(0, this, [this, promise = QPointer(promise), apiKey, apiSecret, accountName, scopes]() {
            d->store()->readAccount(apiKey, accountName, [this, promise, apiKey, apiSecret, accountName, scopes](bool success, const AccountPtr &account) {
                if (!promise || promise->d->isFinished()) {
                    return; // canceled
                }
                if (!success) {
                    promise->d->setError(tr("Failed to read account store"));
                    return;
                }

                if (!account) {
                    d->createAccount(promise, apiKey, apiSecret, accountName, scopes);
                } else {
                    if (d->compareScopes(account->scopes(), scopes)) {
                        // Don't hand out obviously expired tokens
                        if (account->expireDateTime() <= QDateTime::currentDateTime()) {
                            d->updateAccount(promise, apiKey, apiSecret, account, scopes);
                        } else {
                            promise->d->setAccount(account);
                        }
                    } else {
                        // Since installed apps can't keep the API secret truly a secret
                        // incremental authorization is not allowed by Google so we need
                        // to request a completely new token from scratch.
                        account->setAccessToken({});
                        account->setRefreshToken({});
                        account->setExpireDateTime({});
                        d->updateAccount(promise, apiKey, apiSecret, account, scopes);
                    }
                }
            });
        });
        promise->d->setRunning();
    }
    return promise;
}

AccountPromise *AccountManager::refreshTokens(const QString &apiKey, const QString &apiSecret, const QString &accountName)
{
    auto promise = d->createPromise(apiKey, accountName);
    if (!promise->d->isRunning()) {
        QTimer::singleShot(0, this, [this, promise = QPointer(promise), apiKey, apiSecret, accountName]() {
            d->store()->readAccount(apiKey, accountName, [this, apiKey, promise, apiSecret](bool success, const AccountPtr &account) {
                if (!promise || promise->d->isFinished()) {
                    return; // canceled
                }
                if (!success) {
                    promise->d->setError(tr("Failed to read account store"));
                    return;
                }

                if (!account) {
                    promise->d->setAccount({});
                } else {
                    d->updateAccount(promise, apiKey, apiSecret, account, {});
                }
            });
        });
        promise->d->setRunning();
    }
    return promise;
}

AccountPromise *AccountManager::findAccount(const QString &apiKey, const QString &accountName, const QList<QUrl> &scopes)
{
    auto promise = new AccountPromise(this);
    QTimer::singleShot(0, this, [this, promise = QPointer(promise), apiKey, accountName, scopes]() {
        d->store()->readAccount(apiKey, accountName, [this, promise, scopes](bool success, const AccountPtr &account) {
            if (!promise || promise->d->isFinished()) {
                return; // canceled
            }
            if (!success) {
                promise->d->setError(tr("Failed to read account store"));
                return;
            }

            if (!account) {
                promise->d->setAccount({});
            } else {
                const auto currentScopes = account->scopes();
                if (scopes.isEmpty() || d->compareScopes(currentScopes, scopes)) {
                    promise->d->setAccount(account);
                } else {
                    promise->d->setAccount({});
                }
            }
        });
    });
    promise->d->setRunning();
    return promise;
}

void AccountManager::removeScopes(const QString &apiKey, const QString &accountName, const QList<QUrl> &removedScopes)
{
    d->store()->readAccount(apiKey, accountName, [this, apiKey, accountName, removedScopes](bool success, const AccountPtr &account) {
        if (!success || !account) {
            return;
        }

        const auto done = [](bool saved) {
            if (!saved) {
                qCWarning(KGAPIDebug, "Failed to save reduced account scopes");
            }
        };
        for (const auto &scope : removedScopes) {
            account->removeScope(scope);
        }
        if (account->scopes().isEmpty()) {
            d->store()->removeAccount(apiKey, accountName, done);
        } else {
            // Since installed apps can't keep the API secret truly a secret
            // incremental authorization is not allowed by Google so we need
            // to request a completely new token from scratch.
            account->setAccessToken({});
            account->setRefreshToken({});
            account->setExpireDateTime({});
            d->store()->writeAccount(apiKey, account, done);
        }
    });
}

#include "moc_accountmanager.cpp"
