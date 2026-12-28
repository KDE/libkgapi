/*
    SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#pragma once

#include "kgapicore_export.h"
#include "types.h"

#include <QObject>
#include <functional>

namespace KGAPI2
{

class AccountStorage;
// Exported for tests, otherwise a private class
class KGAPICORE_EXPORT AccountStorageFactory
{
public:
    static AccountStorageFactory *instance();

    virtual ~AccountStorageFactory();
    virtual AccountStorage *create() const = 0;

protected:
    explicit AccountStorageFactory();

    static AccountStorageFactory *sFactory;

private:
    Q_DISABLE_COPY(AccountStorageFactory)
};

class AccountStorage : public QObject
{
public:
    // A successful read with a null account means that there is no entry.
    using ReadCallback = std::function<void(bool, const AccountPtr &)>;
    using WriteCallback = std::function<void(bool)>;

    virtual void readAccount(const QString &apiKey, const QString &accountName, const ReadCallback &callback) = 0;
    virtual void writeAccount(const QString &apiKey, const AccountPtr &account, const WriteCallback &callback) = 0;
    virtual void removeAccount(const QString &apiKey, const QString &accountName, const WriteCallback &callback) = 0;

protected:
    static AccountPtr parseAccount(const QString &str);
    static QString serializeAccount(const AccountPtr &account);
};

}
