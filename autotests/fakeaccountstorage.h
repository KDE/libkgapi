/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#pragma once

#include "accountstorage_p.h"

#include <QList>
#include <QMap>

class FakeAccountStorage : public KGAPI2::AccountStorage
{
public:
    explicit FakeAccountStorage();

    void readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback) override;
    void writeAccount(const QString &apiKey, const KGAPI2::AccountPtr &account, const WriteCallback &callback) override;
    void removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback) override;

    KGAPI2::AccountPtr generateAccount(const QString &apiKey, const QString &accountName, const QList<QUrl> &scopes);

    bool failRead = false;
    bool failWrite = false;
    bool deferRead = false;
    QList<std::function<void()>> pendingReads;
    bool deferWrite = false;
    WriteCallback pendingWrite;
    QMap<QString, KGAPI2::AccountPtr> mStore;
};

class FakeAccountStorageFactory : public KGAPI2::AccountStorageFactory
{
public:
    FakeAccountStorageFactory();
    ~FakeAccountStorageFactory() override;

    KGAPI2::AccountStorage *create() const override;
    FakeAccountStorage *fakeStore() const;

private:
    FakeAccountStorage *mStore;
};
