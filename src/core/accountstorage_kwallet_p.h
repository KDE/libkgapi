/*
    SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#pragma once

#include "accountstorage_p.h"

#include <QList>

namespace KWallet
{
class Wallet;
}

namespace KGAPI2
{

class KWalletStorageFactory : public AccountStorageFactory
{
public:
    AccountStorage *create() const override;
};

class KWalletStorage : public AccountStorage
{
public:
    explicit KWalletStorage();
    ~KWalletStorage() override;

    void readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback) override;
    void writeAccount(const QString &apiKey, const AccountPtr &account, const WriteCallback &callback) override;
    void removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback) override;

private:
    void open(const std::function<void(bool)> &callback);
    bool opened() const;
    AccountPtr getAccount(const QString &apiKey, const QString &accountName);
    bool storeAccount(const QString &apiKey, const AccountPtr &account);

    QList<std::function<void(bool)>> mOpenCallbacks;
    KWallet::Wallet *mWallet = nullptr;
};

}
