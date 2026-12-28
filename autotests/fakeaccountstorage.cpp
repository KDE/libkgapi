/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#include "fakeaccountstorage.h"
#include "account.h"

#include <QDateTime>
#include <QUuid>

using namespace KGAPI2;

FakeAccountStorage::FakeAccountStorage()
{
}

void FakeAccountStorage::readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback)
{
    const auto account = mStore.value(apiKey + accountName);
    if (deferRead) {
        const auto snapshot = account ? AccountPtr::create(*account) : AccountPtr{};
        pendingReads.append([callback, snapshot]() {
            callback(true, snapshot);
        });
    } else {
        callback(!failRead, account);
    }
}

void FakeAccountStorage::writeAccount(const QString &apiKey, const AccountPtr &account, const WriteCallback &callback)
{
    if (!failWrite) {
        mStore[apiKey + account->accountName()] = account;
    }
    if (deferWrite) {
        pendingWrite = callback;
    } else {
        callback(!failWrite);
    }
}

void FakeAccountStorage::removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback)
{
    mStore.remove(apiKey + accountName);
    callback(true);
}

AccountPtr FakeAccountStorage::generateAccount(const QString &apiKey, const QString &accountName, const QList<QUrl> &scopes)
{
    const auto acc = AccountPtr::create(accountName, QUuid::createUuid().toString(), QUuid::createUuid().toString(), scopes);
    acc->setExpireDateTime(QDateTime::currentDateTime().addDays(1));
    mStore[apiKey + accountName] = acc;
    return acc;
}

FakeAccountStorageFactory::FakeAccountStorageFactory()
{
    mStore = new FakeAccountStorage();
    sFactory = this;
}

FakeAccountStorageFactory::~FakeAccountStorageFactory()
{
    delete mStore;
    sFactory = nullptr;
}

KGAPI2::AccountStorage *FakeAccountStorageFactory::create() const
{
    return mStore;
}

FakeAccountStorage *FakeAccountStorageFactory::fakeStore() const
{
    return mStore;
}
