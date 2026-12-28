/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#include <QDesktopServices>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>

#include <functional>

#include "account.h"
#include "accountmanager.h"
#include "accountstorage_p.h"
#include "fakeaccountstorage.h"
#include "fakeauthbrowser.h"
#include "fakenetworkaccessmanager.h"
#include "fakenetworkaccessmanagerfactory.h"
#include "fakenetworkreply.h"
#include "testutils.h"

using namespace KGAPI2;

namespace
{

const auto ApiKey1 = QStringLiteral("Key1");
const auto SecretKey1 = QStringLiteral("Secret1");
const auto Account1 = QStringLiteral("jonh.doe@fakegmail.invalid");

}

class TestableAccountManager : public AccountManager
{
    Q_OBJECT
public:
    explicit TestableAccountManager(QObject *parent = nullptr)
        : AccountManager(parent)
    {
        sInstance = this;
    }

    ~TestableAccountManager() override
    {
        sInstance = nullptr;
    }

    FakeAccountStorage *fakeStore() const
    {
        return mStorageFactory.fakeStore();
    }

private:
    FakeAccountStorageFactory mStorageFactory;
};

class UrlHandler : public QObject
{
    Q_OBJECT
public:
    explicit UrlHandler(const std::function<void()> &callback)
        : mCallback(callback)
    {
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "open");
    }

    ~UrlHandler() override
    {
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
    }

public Q_SLOTS:
    void open(const QUrl &)
    {
        mCallback();
    }

private:
    std::function<void()> mCallback;
};

class AccountManagerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        NetworkAccessManagerFactory::setFactory(new FakeNetworkAccessManagerFactory);
    }

    void testStorageReadFailure()
    {
        TestableAccountManager manager;
        manager.fakeStore()->failRead = true;
        const auto promise = manager.findAccount(ApiKey1, Account1);
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QVERIFY(promise->hasError());
        QVERIFY(!promise->account());
    }

    void testStorageWriteFailure()
    {
        FakeAuthBrowser authBrowser;
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_part1_request.txt"), QFINDTESTDATA("data/accountmanager_part1_response.txt"), false),
             scenarioFromFile(QFINDTESTDATA("data/accountinfo_fetch_request.txt"), QFINDTESTDATA("data/accountinfo_fetch_response.txt"))});

        TestableAccountManager manager;
        manager.fakeStore()->failWrite = true;
        const auto promise = manager.getAccount(ApiKey1, SecretKey1, Account1, {Account::peopleScopeUrl()});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QVERIFY(promise->hasError());
        QVERIFY(!promise->account());
    }

    void testCancelDuringWrite_data()
    {
        QTest::addColumn<bool>("waitForDeletion");
        QTest::newRow("before promise deletion") << false;
        QTest::newRow("after promise deletion") << true;
    }

    void testCancelDuringWrite()
    {
        QFETCH(bool, waitForDeletion);
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false)});

        TestableAccountManager manager;
        auto store = manager.fakeStore();
        store->deferWrite = true;
        auto account = store->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});
        account->setRefreshToken(QStringLiteral("FakeRefreshToken"));

        const auto promise = manager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QSignalSpy spy(promise, &AccountPromise::finished);
        QTRY_VERIFY(store->pendingWrite);
        QCOMPARE(spy.count(), 0);
        promise->cancel();
        if (!waitForDeletion) {
            store->pendingWrite(true);
            QVERIFY(!promise->account());
            QCOMPARE(spy.count(), 1);
            return;
        }

        QPointer<AccountPromise> canceled = promise;
        QSignalSpy next(manager.findAccount(ApiKey1, Account1), &AccountPromise::finished);
        QSignalSpy other(manager.findAccount(ApiKey1, QStringLiteral("other@example.invalid")), &AccountPromise::finished);
        QVERIFY(other.wait());
        QTRY_VERIFY(!canceled);
        QCOMPARE(next.count(), 0);
        store->pendingWrite(true);
        QVERIFY(next.wait());
    }

    void testGetNewAccount()
    {
        FakeAuthBrowser authBrowser;
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_part1_request.txt"), QFINDTESTDATA("data/accountmanager_part1_response.txt"), false),
             scenarioFromFile(QFINDTESTDATA("data/accountinfo_fetch_request.txt"), QFINDTESTDATA("data/accountinfo_fetch_response.txt"))});

        TestableAccountManager accountManager;
        const auto promise = accountManager.getAccount(ApiKey1, SecretKey1, Account1, {Account::peopleScopeUrl()});

        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        const auto account = promise->account();
        QVERIFY(account);
        QCOMPARE(account->accountName(), Account1);
        const QList<QUrl> expectedScopes = {Account::peopleScopeUrl(), Account::accountInfoEmailScopeUrl()};
        QCOMPARE(account->scopes(), expectedScopes);
        QVERIFY(!account->accessToken().isEmpty());
        QVERIFY(!account->refreshToken().isEmpty());
        QVERIFY(account->expireDateTime().isValid());

        const auto storeAccount = accountManager.fakeStore()->mStore.value(ApiKey1 + Account1);
        QVERIFY(storeAccount);
        QCOMPARE(*storeAccount, *account);

        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false)});
        const auto refresh = accountManager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QSignalSpy refreshed(refresh, &AccountPromise::finished);
        QVERIFY(refreshed.wait());
        QVERIFY(refresh->account());
        QCOMPARE(refresh->account()->accessToken(), QStringLiteral("NewAccessToken"));
    }

    void testCancel()
    {
        int browserOpened = 0;
        UrlHandler handler([&browserOpened] {
            ++browserOpened;
        });

        TestableAccountManager accountManager;
        const auto getAccount = [&accountManager] {
            return accountManager.getAccount(ApiKey1, SecretKey1, Account1, {Account::peopleScopeUrl()});
        };

        // Before the request was started
        QPointer<AccountPromise> promise = getAccount();
        QSignalSpy earlySpy(promise.get(), &AccountPromise::finished);
        promise->cancel();
        promise->cancel();
        QCOMPARE(earlySpy.count(), 1);
        QVERIFY(promise->hasError());
        QTRY_VERIFY(!promise);
        QTest::qWait(50);
        QCOMPARE(browserOpened, 0);

        // While waiting for the user
        promise = getAccount();
        QTRY_COMPARE(browserOpened, 1);
        QSignalSpy spy(promise.get(), &AccountPromise::finished);
        promise->cancel();
        QCOMPARE(spy.count(), 1);
        QVERIFY(promise->hasError());
        QVERIFY(!promise->account());

        // The next request doesn't reuse the canceled one
        const auto nextPromise = getAccount();
        QVERIFY(nextPromise != promise);
        QTRY_COMPARE(browserOpened, 2);
        nextPromise->cancel();
    }

    void testGetExistingAccount()
    {
        TestableAccountManager accountManager;

        const auto insertedAccount = AccountPtr::create(*accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl()}));
        QVERIFY(insertedAccount);

        const auto promise = accountManager.getAccount(ApiKey1, SecretKey1, Account1, {Account::peopleScopeUrl()});
        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        QVERIFY(promise->account());

        QCOMPARE(*promise->account(), *insertedAccount);
    }

    void testMergeAccountScopes()
    {
        FakeAuthBrowser authBrowser;
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_part1_request.txt"), QFINDTESTDATA("data/accountmanager_part1_response.txt"), false),
             scenarioFromFile(QFINDTESTDATA("data/accountinfo_fetch_request.txt"), QFINDTESTDATA("data/accountinfo_fetch_response.txt"))});

        TestableAccountManager accountManager;
        const auto insertedAccount = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl()});
        QVERIFY(insertedAccount);
        auto expectedAccount = AccountPtr::create(*insertedAccount);
        expectedAccount->setScopes({Account::peopleScopeUrl(), Account::calendarScopeUrl(), Account::accountInfoEmailScopeUrl()});

        const auto promise = accountManager.getAccount(ApiKey1, SecretKey1, Account1, {Account::calendarScopeUrl()});
        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        const auto account = promise->account();
        QVERIFY(account);
        QCOMPARE(account->accountName(), Account1);
        QVERIFY(!account->accessToken().isEmpty());
        QVERIFY(!account->refreshToken().isEmpty());
        QVERIFY(account->expireDateTime().isValid());
        QCOMPARE(account->scopes(), expectedAccount->scopes());

        const auto storeAccount = accountManager.fakeStore()->mStore.value(ApiKey1 + Account1);
        QVERIFY(storeAccount);
        QCOMPARE(storeAccount->accountName(), Account1);
        QVERIFY(!storeAccount->accessToken().isEmpty());
        QVERIFY(!storeAccount->refreshToken().isEmpty());
        QVERIFY(storeAccount->expireDateTime().isValid());
        QCOMPARE(storeAccount->scopes(), expectedAccount->scopes());
    }

    void testOverlappingRemovals()
    {
        TestableAccountManager manager;
        auto store = manager.fakeStore();
        store->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl(), Account::calendarScopeUrl(), Account::mailScopeUrl()});
        store->deferRead = true;
        manager.removeScopes(ApiKey1, Account1, {Account::peopleScopeUrl()});
        manager.removeScopes(ApiKey1, Account1, {Account::calendarScopeUrl()});
        QTRY_VERIFY(!store->pendingReads.isEmpty());
        store->pendingReads.takeFirst()();
        QTRY_VERIFY(!store->pendingReads.isEmpty());
        store->pendingReads.takeFirst()();
        const auto account = store->mStore.value(ApiKey1 + Account1);
        QVERIFY(account);
        QCOMPARE(account->scopes(), QList<QUrl>{Account::mailScopeUrl()});
    }

    void testRemovalBetweenRequests()
    {
        TestableAccountManager manager;
        manager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl()});
        const auto first = manager.refreshTokens(ApiKey1, SecretKey1, Account1);
        manager.removeScopes(ApiKey1, Account1, {Account::peopleScopeUrl()});
        const auto second = manager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QVERIFY(first != second);
        first->cancel();
        QCOMPARE(manager.refreshTokens(ApiKey1, SecretKey1, Account1), second);
        QSignalSpy spy(second, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QVERIFY(!second->hasError());
        QVERIFY(!second->account());
    }

    void testLookupDuringRemoval()
    {
        TestableAccountManager manager;
        auto store = manager.fakeStore();
        store->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl()});
        store->deferRead = true;
        manager.removeScopes(ApiKey1, Account1, {Account::peopleScopeUrl()});
        const auto lookup = manager.findAccount(ApiKey1, Account1);
        bool found = true;
        connect(lookup, &AccountPromise::finished, this, [&](AccountPromise *result) {
            found = result->hasError() || result->account();
        });
        QSignalSpy spy(lookup, &AccountPromise::finished);
        QTRY_VERIFY(!store->pendingReads.isEmpty());
        store->deferRead = false;
        QSignalSpy other(manager.findAccount(ApiKey1, QStringLiteral("other@example.invalid")), &AccountPromise::finished);
        QVERIFY(other.wait());
        store->pendingReads.takeFirst()();
        QTRY_COMPARE(spy.count(), 1);
        QVERIFY(!found);
    }

    void testRemoveAccountScopes()
    {
        TestableAccountManager accountManager;
        accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl(), Account::calendarScopeUrl()});

        accountManager.removeScopes(ApiKey1, Account1, {Account::peopleScopeUrl()});

        const auto storeAccount = accountManager.fakeStore()->mStore.value(ApiKey1 + Account1);
        QVERIFY(storeAccount);
        QCOMPARE(storeAccount->accountName(), Account1);
        QVERIFY(storeAccount->accessToken().isEmpty());
        QVERIFY(storeAccount->refreshToken().isEmpty());
        QVERIFY(storeAccount->expireDateTime().isNull());
        QCOMPARE(storeAccount->scopes(), QList<QUrl>{Account::calendarScopeUrl()});
    }

    void testRemoveAllScopes()
    {
        TestableAccountManager accountManager;
        accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::peopleScopeUrl(), Account::calendarScopeUrl()});

        accountManager.removeScopes(ApiKey1, Account1, {Account::peopleScopeUrl(), Account::calendarScopeUrl()});

        QVERIFY(!accountManager.fakeStore()->mStore.contains(ApiKey1 + Account1));
    }

    void testFindInvalidAccount()
    {
        TestableAccountManager accountManager;

        const auto promise = accountManager.findAccount(ApiKey1, Account1);
        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(promise->account(), AccountPtr());
    }

    void testFindValidAccount()
    {
        TestableAccountManager accountManager;

        const auto insertedAccount = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});

        const auto promise = accountManager.findAccount(ApiKey1, Account1);
        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        QVERIFY(promise->account());
        QCOMPARE(*promise->account(), *insertedAccount);
    }

    void testReauthenticateAfterInvalidGrant()
    {
        FakeAuthBrowser authBrowser;
        auto scenario = scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false);
        scenario.responseCode = 400;
        scenario.responseData = "{\"error\":\"invalid_grant\"}";
        auto signIn = scenarioFromFile(QFINDTESTDATA("data/accountmanager_part1_request.txt"), QFINDTESTDATA("data/accountmanager_part1_response.txt"), false);
        signIn.responseData.replace("FakeRefreshToken", "ReplacementToken");
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenario, signIn, scenarioFromFile(QFINDTESTDATA("data/accountinfo_fetch_request.txt"), QFINDTESTDATA("data/accountinfo_fetch_response.txt"))});

        TestableAccountManager accountManager;
        auto account = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});
        account->setRefreshToken(QStringLiteral("FakeRefreshToken"));
        auto promise = accountManager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QVERIFY(promise->account());
        QCOMPARE(promise->account()->accessToken(), QStringLiteral("FakeAccessToken"));
        QCOMPARE(accountManager.fakeStore()->mStore.value(ApiKey1 + Account1)->refreshToken(), QStringLiteral("ReplacementToken"));
    }

    void testInvalidGrant()
    {
        auto scenario = scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false);
        scenario.responseCode = 400;
        scenario.responseData = "{\"error\":\"invalid_grant\"}";
        FakeNetworkAccessManagerFactory::get()->setScenarios({scenario});

        TestableAccountManager accountManager;
        auto account = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});
        account->setRefreshToken(QStringLiteral("FakeRefreshToken"));
        bool browserOpened = false;
        UrlHandler handler([&browserOpened] {
            browserOpened = true;
        });
        auto promise = accountManager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QSignalSpy spy(promise, &AccountPromise::finished);
        QTRY_VERIFY(browserOpened);
        const auto stored = accountManager.fakeStore()->mStore.value(ApiKey1 + Account1);
        QVERIFY(stored);
        QVERIFY(stored->refreshToken().isEmpty());
        QVERIFY(stored->accessToken().isEmpty());
        QVERIFY(stored->expireDateTime().isNull());
        QCOMPARE(spy.count(), 0);
        promise->cancel();
        QCOMPARE(spy.count(), 1);
    }

    void testOtherRefreshError()
    {
        auto scenario = scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false);
        scenario.responseCode = 400;
        scenario.responseData = "{\"error\":\"invalid_client\"}";
        FakeNetworkAccessManagerFactory::get()->setScenarios({scenario});

        TestableAccountManager accountManager;
        auto account = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});
        account->setRefreshToken(QStringLiteral("FakeRefreshToken"));
        auto promise = accountManager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QVERIFY(promise->hasError());
        QCOMPARE(account->refreshToken(), QStringLiteral("FakeRefreshToken"));
    }

    void testRefreshTokens()
    {
        FakeAuthBrowser authBrowser;
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/accountmanager_refresh_request.txt"), QFINDTESTDATA("data/accountmanager_refresh_response.txt"), false)});

        TestableAccountManager accountManager;

        auto insertedAccount = accountManager.fakeStore()->generateAccount(ApiKey1, Account1, {Account::calendarScopeUrl()});
        insertedAccount->setRefreshToken(QStringLiteral("FakeRefreshToken"));

        const auto promise = accountManager.refreshTokens(ApiKey1, SecretKey1, Account1);
        QCOMPARE(promise->account(), AccountPtr{});
        QSignalSpy spy(promise, &AccountPromise::finished);
        QVERIFY(spy.wait());
        QCOMPARE(spy.count(), 1);
        QVERIFY(promise->account());
        QCOMPARE(promise->account()->accountName(), insertedAccount->accountName());
        QCOMPARE(promise->account()->accessToken(), QStringLiteral("NewAccessToken"));
    }
};

QTEST_MAIN(AccountManagerTest)

#include "accountmanagertest.moc"
