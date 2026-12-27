/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#include <QObject>
#include <QTest>

#include "calendartestutils.h"
#include "fakenetworkaccessmanagerfactory.h"
#include "testutils.h"

#include "account.h"
#include "calendarservice.h"
#include "event.h"
#include "eventfetchjob.h"
#include "types.h"

using namespace KGAPI2;

Q_DECLARE_METATYPE(QList<FakeNetworkAccessManager::Scenario>)
Q_DECLARE_METATYPE(KGAPI2::EventsList)

class EventFetchJobTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase()
    {
        NetworkAccessManagerFactory::setFactory(new FakeNetworkAccessManagerFactory);
    }

    void testFetchAll_data()
    {
        QTest::addColumn<bool>("fetchBirthdays");
        QTest::newRow("default") << false;
        QTest::newRow("include birthdays") << true;
    }

    void testFetchAll()
    {
        QFETCH(bool, fetchBirthdays);
        auto first = scenarioFromFile(QFINDTESTDATA("data/events_fetch_page1_request.txt"), QFINDTESTDATA("data/events_fetch_page1_response.txt"));
        auto second = scenarioFromFile(QFINDTESTDATA("data/events_fetch_page2_request.txt"), QFINDTESTDATA("data/events_fetch_page2_response.txt"));
        if (!fetchBirthdays) {
            for (auto *scenario : {&first, &second}) {
                scenario->requestUrl.setQuery(scenario->requestUrl.query().remove(QStringLiteral("eventTypes=birthday&")));
            }
        }
        FakeNetworkAccessManagerFactory::get()->setScenarios({first, second});
        const EventsList events = {eventFromFile(QFINDTESTDATA("data/event1.json")), eventFromFile(QFINDTESTDATA("data/event2.json"))};

        auto account = AccountPtr::create(QStringLiteral("MockAccount"), QStringLiteral("MockToken"));
        auto job = new EventFetchJob(QStringLiteral("MockAccount"), account);
        QVERIFY(!job->fetchBirthdays());
        job->setFetchBirthdays(fetchBirthdays);
        QVERIFY(execJob(job));
        const auto items = job->items();
        QCOMPARE(items.count(), events.count());
        for (int i = 0; i < events.count(); ++i) {
            const auto returnedEvent = items.at(i).dynamicCast<Event>();
            const auto expectedEvent = events.at(i);
            QVERIFY(returnedEvent);
            QCOMPARE(*returnedEvent, *expectedEvent);
        }
    }

    void testAnniversary()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"id\":\"anniversary\",\"eventType\":\"birthday\","
            "\"birthdayProperties\":{\"type\":\"anniversary\"},"
            "\"start\":{\"date\":\"2026-04-20\"},\"end\":{\"date\":\"2026-04-21\"}}");
        QVERIFY(event);
        QCOMPARE(event->eventType(), Event::EventType::Birthday);
        QCOMPARE(CalendarService::eventTypeToString(event->eventType()), QStringLiteral("birthday"));
    }

    void testFetchSingle()
    {
        FakeNetworkAccessManagerFactory::get()->setScenarios(
            {scenarioFromFile(QFINDTESTDATA("data/event1_fetch_request.txt"), QFINDTESTDATA("data/event1_fetch_response.txt"))

            });
        const auto event = eventFromFile(QFINDTESTDATA("data/event1.json"));

        auto account = AccountPtr::create(QStringLiteral("MockAccount"), QStringLiteral("MockToken"));
        auto job = new EventFetchJob(event->id(), QStringLiteral("MockAccount"), account);
        QVERIFY(execJob(job));
        const auto items = job->items();
        QCOMPARE(items.count(), 1);
        const auto returnedEvent = items.at(0).dynamicCast<Event>();
        QVERIFY(returnedEvent);
        QCOMPARE(*returnedEvent, *event);
    }
};

QTEST_GUILESS_MAIN(EventFetchJobTest)

#include "eventfetchjobtest.moc"
