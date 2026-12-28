/*
    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "accountstorage_p.h"
#include "account.h"
#include "debug.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <qt6keychain/keychain.h>

using namespace KGAPI2;

namespace
{
const QString Service = QStringLiteral("org.kde.libkgapi");

QString entryKey(const QString &apiKey, const QString &accountName)
{
    // Keep both identifiers out of the Keychain item's searchable metadata.
    const auto identifiers = QJsonDocument(QJsonArray{apiKey, accountName}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(identifiers, QCryptographicHash::Sha256).toHex());
}

class KeychainStorage final : public AccountStorage
{
public:
    void readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback) override
    {
        auto job = new QKeychain::ReadPasswordJob(Service, this);
        job->setKey(entryKey(apiKey, accountName));
        connect(job, &QKeychain::Job::finished, this, [job, accountName, callback]() {
            if (job->error() == QKeychain::EntryNotFound) {
                callback(true, {});
                return;
            }
            if (job->error() != QKeychain::NoError) {
                callback(false, {});
                return;
            }
            const auto account = parseAccount(job->textData());
            if (!account || account->accountName().isEmpty()) {
                // A fresh sign-in can replace a malformed entry.
                callback(true, {});
                return;
            }
            if (account->accountName() != accountName) {
                callback(false, {});
                return;
            }
            callback(true, account);
        });
        job->start();
    }

    void writeAccount(const QString &apiKey, const AccountPtr &account, const WriteCallback &callback) override
    {
        auto job = new QKeychain::WritePasswordJob(Service, this);
        job->setKey(entryKey(apiKey, account->accountName()));
        job->setTextData(serializeAccount(account));
        connect(job, &QKeychain::Job::finished, this, [job, callback]() {
            if (job->error() != QKeychain::NoError) {
                qCWarning(KGAPIDebug) << "Keychain write failed:" << job->errorString();
            }
            callback(job->error() == QKeychain::NoError);
        });
        job->start();
    }

    void removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback) override
    {
        auto job = new QKeychain::DeletePasswordJob(Service, this);
        job->setKey(entryKey(apiKey, accountName));
        connect(job, &QKeychain::Job::finished, this, [job, callback]() {
            callback(job->error() == QKeychain::NoError || job->error() == QKeychain::EntryNotFound);
        });
        job->start();
    }
};

class KeychainStorageFactory final : public AccountStorageFactory
{
    AccountStorage *create() const override
    {
        return new KeychainStorage;
    }
};
}

AccountStorageFactory *AccountStorageFactory::instance()
{
    if (!sFactory) {
        sFactory = new KeychainStorageFactory;
    }
    return sFactory;
}
