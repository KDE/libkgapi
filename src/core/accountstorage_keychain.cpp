/*
    SPDX-FileCopyrightText: 2026 Till Adam <adam@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "account.h"
#include "accountstorage_p.h"
#include "debug.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <qt6keychain/keychain.h>

using namespace KGAPI2;

namespace
{
const QString Service = QStringLiteral("org.kde.libkgapi");
// KWallet folder used before the switch to QtKeychain, with one map per API key
const QString LegacyService = QStringLiteral("LibKGAPI");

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
        connect(job, &QKeychain::Job::finished, this, [this, job, apiKey, accountName, callback]() {
            if (job->error() == QKeychain::EntryNotFound) {
                migrateLegacyAccount(apiKey, accountName, callback);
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
        writeEntry(entryKey(apiKey, account->accountName()), serializeAccount(account), callback);
    }

    void removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback) override
    {
        readLegacyAccount(apiKey, accountName, [this, apiKey, accountName, callback](bool success, const AccountPtr &legacyAccount) {
            const auto key = entryKey(apiKey, accountName);
            if (!success || legacyAccount) {
                // An empty entry prevents the legacy account from being migrated again.
                writeEntry(key, QStringLiteral("{}"), callback);
            } else {
                deleteEntry(key, callback);
            }
        });
    }

private:
    void readLegacyAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback)
    {
        auto job = new QKeychain::ReadPasswordJob(LegacyService, this);
        job->setKey(apiKey);
        connect(job, &QKeychain::Job::finished, this, [job, accountName, callback]() {
            if (job->error() == QKeychain::EntryNotFound) {
                callback(true, {});
                return;
            }
            // QtKeychain returns KWallet maps as JSON objects.
            const auto accounts = QJsonDocument::fromJson(job->textData().toUtf8());
            if (job->error() != QKeychain::NoError || !accounts.isObject()) {
                qCWarning(KGAPIDebug) << "Failed to read accounts from KWallet:" << job->errorString();
                callback(false, {});
                return;
            }
            const auto account = accounts.object().value(accountName);
            callback(true, account.isString() ? parseAccount(account.toString()) : AccountPtr{});
        });
        job->start();
    }

    void migrateLegacyAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback)
    {
        readLegacyAccount(apiKey, accountName, [this, apiKey, callback](bool success, const AccountPtr &account) {
            if (!account) {
                callback(success, {});
                return;
            }
            // Keep the legacy entry for older versions. A failed copy is retried on the next read.
            writeAccount(apiKey, account, [account, callback](bool) {
                callback(true, account);
            });
        });
    }

    void writeEntry(const QString &key, const QString &data, const WriteCallback &callback)
    {
        auto job = new QKeychain::WritePasswordJob(Service, this);
        job->setKey(key);
        job->setTextData(data);
        connect(job, &QKeychain::Job::finished, this, [job, callback]() {
            if (job->error() != QKeychain::NoError) {
                qCWarning(KGAPIDebug) << "Keychain write failed:" << job->errorString();
            }
            callback(job->error() == QKeychain::NoError);
        });
        job->start();
    }

    void deleteEntry(const QString &key, const WriteCallback &callback)
    {
        auto job = new QKeychain::DeletePasswordJob(Service, this);
        job->setKey(key);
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
