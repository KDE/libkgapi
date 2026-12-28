/*
    SPDX-FileCopyrightText: 2026 Till Adam <adam@kde.org>

    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
*/

#include "account.h"
#include "accountstorage_p.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>
#include <qt6keychain/keychain.h>
#include <QUuid>
#include <memory>

using namespace KGAPI2;
using namespace Qt::Literals::StringLiterals;

class KeychainStorageTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void invalidEntry_data()
    {
        QTest::addColumn<QString>("data");
        QTest::addColumn<bool>("recoverable");
        QTest::newRow("malformed") << u"{"_s << true;
        QTest::newRow("missing name") << u"{}"_s << true;
        QTest::newRow("different account") << uR"({"name":"other@example.invalid"})"_s << false;
    }

    void invalidEntry()
    {
        QFETCH(QString, data);
        QFETCH(bool, recoverable);
        const auto key = QUuid::createUuid().toString();
        const auto name = u"test@example.invalid"_s;
        const auto identifiers = QJsonDocument(QJsonArray{key, name}).toJson(QJsonDocument::Compact);
        QKeychain::WritePasswordJob write(u"org.kde.libkgapi"_s);
        write.setAutoDelete(false);
        write.setKey(QString::fromLatin1(QCryptographicHash::hash(identifiers, QCryptographicHash::Sha256).toHex()));
        write.setTextData(data);
        QSignalSpy spy(&write, &QKeychain::Job::finished);
        write.start();
        QVERIFY(spy.wait());
        QCOMPARE(write.error(), QKeychain::NoError);

        std::unique_ptr<AccountStorage> store(AccountStorageFactory::instance()->create());
        bool done = false;
        bool success = false;
        AccountPtr result;
        store->readAccount(key, name, [&](bool ok, const AccountPtr &account) {
            success = ok;
            result = account;
            done = true;
        });
        QTRY_VERIFY(done);
        bool removed = false;
        store->removeAccount(key, name, [&](bool ok) {
            removed = ok;
        });
        QTRY_VERIFY(removed);
        QVERIFY(!result);
        QCOMPARE(success, recoverable);
    }

    void roundTrip()
    {
        const auto key = QUuid::createUuid().toString();
        const auto name = u"test@example.invalid"_s;
        const auto scopes = QList<QUrl>{Account::mailScopeUrl()};
        const auto account = AccountPtr::create(name, u"first"_s, u"refresh"_s, scopes);
        account->setExpireDateTime(QDateTime::fromSecsSinceEpoch(1900000000, QTimeZone::UTC));
        std::unique_ptr<AccountStorage> store(AccountStorageFactory::instance()->create());
        bool done = false;
        bool success = false;
        AccountPtr result;
        const auto read = [&](const QString &client, const QString &user) {
            done = false;
            store->readAccount(client, user, [&](bool ok, const AccountPtr &value) {
                success = ok;
                result = value;
                done = true;
            });
            return QTest::qWaitFor([&]() { return done; }) && success;
        };
        const auto write = [&]() {
            done = false;
            store->writeAccount(key, account, [&](bool ok) {
                success = ok;
                done = true;
            });
            return QTest::qWaitFor([&]() { return done; }) && success;
        };

        QVERIFY(read(key, name));
        QVERIFY(!result);
        QVERIFY(write());
        store.reset(AccountStorageFactory::instance()->create());
        QVERIFY(read(key, name));
        QVERIFY(result);
        QCOMPARE(result->accessToken(), account->accessToken());
        QCOMPARE(result->refreshToken(), account->refreshToken());
        QCOMPARE(result->expireDateTime(), account->expireDateTime());
        QCOMPARE(result->scopes(), scopes);
        QVERIFY(read(key + u"x", name));
        QVERIFY(!result);
        QVERIFY(read(key, u"other@example.invalid"_s));
        QVERIFY(!result);
        account->setAccessToken(u"second"_s);
        QVERIFY(write());
        QVERIFY(read(key, name));
        QVERIFY(result);
        QCOMPARE(result->accessToken(), account->accessToken());
        done = false;
        store->removeAccount(key, name, [&](bool ok) {
            success = ok;
            done = true;
        });
        QTRY_VERIFY(done);
        QVERIFY(success);
        QVERIFY(read(key, name));
        QVERIFY(!result);
    }
};

QTEST_GUILESS_MAIN(KeychainStorageTest)

#include "keychainstoragetest.moc"
