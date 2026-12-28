/*
    SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "accountstorage_p.h"
#include "account.h"
#include "debug.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <iterator>

using namespace KGAPI2;

namespace
{
const QString AccountNameKey = QStringLiteral("name");
const QString ScopesKey = QStringLiteral("scopes");
const QString AccessTokenKey = QStringLiteral("accessToken");
const QString RefreshTokenKey = QStringLiteral("refreshToken");
const QString ExpiresKey = QStringLiteral("expires");
}

AccountPtr AccountStorage::parseAccount(const QString &str)
{
    const auto doc = QJsonDocument::fromJson(str.toUtf8());
    if (!doc.isObject()) {
        qCWarning(KGAPIDebug, "Failed to parse account from storage");
        return {};
    }
    const auto obj = doc.object();
    QJsonArray scopesArray = obj.value(ScopesKey).toArray();
    QList<QUrl> scopes;
    scopes.reserve(scopesArray.size());
    std::transform(scopesArray.constBegin(), scopesArray.constEnd(), std::back_inserter(scopes), [](const QJsonValue &val) {
        return QUrl::fromEncoded(val.toString().toUtf8());
    });
    auto acc = AccountPtr::create(obj.value(AccountNameKey).toString(), obj.value(AccessTokenKey).toString(), obj.value(RefreshTokenKey).toString(), scopes);
    acc->setExpireDateTime(QDateTime::fromString(obj.value(ExpiresKey).toString(), Qt::ISODate));
    return acc;
}

QString AccountStorage::serializeAccount(const AccountPtr &account)
{
    QJsonArray scopesArray;
    const auto scopes = account->scopes();
    std::transform(scopes.cbegin(), scopes.cend(), std::back_inserter(scopesArray), [](const QUrl &scope) {
        return scope.toString(QUrl::FullyEncoded);
    });
    return QString::fromUtf8(QJsonDocument({{AccountNameKey, account->accountName()},
                                            {AccessTokenKey, account->accessToken()},
                                            {RefreshTokenKey, account->refreshToken()},
                                            {ExpiresKey, account->expireDateTime().toString(Qt::ISODate)},
                                            {ScopesKey, scopesArray}})
                                 .toJson(QJsonDocument::Compact));
}

AccountStorageFactory *AccountStorageFactory::sFactory = nullptr;

AccountStorageFactory::AccountStorageFactory() = default;
AccountStorageFactory::~AccountStorageFactory() = default;
