/*
    SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "account.h"
#include "accountstorage_kwallet_p.h"
#include "debug.h"

#include <KWallet>

#include <QMap>

#include <utility>

using namespace KGAPI2;

namespace
{

const QString FolderName = QStringLiteral("LibKGAPI");
}

AccountStorageFactory *AccountStorageFactory::instance()
{
    if (!sFactory) {
        sFactory = new KWalletStorageFactory();
    }
    return sFactory;
}

AccountStorage *KWalletStorageFactory::create() const
{
    return new KWalletStorage();
}

KWalletStorage::KWalletStorage()
{
}

KWalletStorage::~KWalletStorage()
{
    delete mWallet;
}

void KWalletStorage::open(const std::function<void(bool)> &callback)
{
    if (!mOpenCallbacks.isEmpty()) {
        mOpenCallbacks.append(callback);
        return;
    }
    if (opened()) {
        callback(true);
        return;
    }

    mOpenCallbacks.append(callback);
    delete mWallet;
    mWallet = KWallet::Wallet::openWallet(KWallet::Wallet::NetworkWallet(), 0, KWallet::Wallet::Asynchronous);
    const auto complete = [this](bool success) {
        if (success && mWallet->currentFolder() != FolderName) {
            success = (mWallet->hasFolder(FolderName) || mWallet->createFolder(FolderName)) && mWallet->setFolder(FolderName);
        }
        if (!success) {
            qCWarning(KGAPIDebug, "KWallet: failed to open the account folder");
            if (mWallet) {
                mWallet->deleteLater();
                mWallet = nullptr;
            }
        }
        const auto callbacks = std::exchange(mOpenCallbacks, {});
        for (const auto &notify : callbacks) {
            notify(success);
        }
    };
    if (mWallet) {
        connect(mWallet, &KWallet::Wallet::walletOpened, this, complete, Qt::SingleShotConnection);
    } else {
        complete(false);
    }
}

bool KWalletStorage::opened() const
{
    return mWallet && mWallet->isOpen() && mWallet->currentFolder() == FolderName;
}

void KWalletStorage::readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback)
{
    open([this, apiKey, accountName, callback](bool success) {
        callback(success, success ? getAccount(apiKey, accountName) : AccountPtr{});
    });
}

void KWalletStorage::writeAccount(const QString &apiKey, const AccountPtr &account, const WriteCallback &callback)
{
    // The wallet may have closed while the user was signing in.
    open([this, apiKey, account, callback](bool success) {
        callback(success && storeAccount(apiKey, account));
    });
}

AccountPtr KWalletStorage::getAccount(const QString &apiKey, const QString &accountName)
{
    if (!opened()) {
        qCWarning(KGAPIDebug, "Trying to get an account from a closed wallet!");
        return {};
    }

    QMap<QString, QString> accounts;
    mWallet->readMap(apiKey, accounts);
    const auto accountIt = accounts.constFind(accountName);
    if (accountIt == accounts.cend()) {
        return {};
    }

    return parseAccount(*accountIt);
}

bool KWalletStorage::storeAccount(const QString &apiKey, const AccountPtr &account)
{
    if (!opened()) {
        qCWarning(KGAPIDebug, "Trying to store an account in a closed wallet!");
        return false;
    }

    QMap<QString, QString> accounts;
    if (mWallet->readMap(apiKey, accounts) == 0) {
        accounts[account->accountName()] = serializeAccount(account);
        if (mWallet->writeMap(apiKey, accounts) != 0) {
            qCWarning(KGAPIDebug, "KWallet: failed to write accounts map");
            return false;
        }
    } else {
        qCWarning(KGAPIDebug, "KWallet: failed to read accounts map");
        return false;
    }

    return true;
}

void KWalletStorage::removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback)
{
    QMap<QString, QString> accounts;
    if (!opened() || mWallet->readMap(apiKey, accounts) != 0) {
        callback(false);
        return;
    }
    callback(!accounts.remove(accountName) || mWallet->writeMap(apiKey, accounts) == 0);
}
