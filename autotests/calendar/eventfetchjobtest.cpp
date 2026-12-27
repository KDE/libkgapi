/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#include <QJsonDocument>
#include <QObject>
#include <QTest>
#include <QTimeZone>

#include <KCalendarCore/Recurrence>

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
        QVERIFY(!job->isIncremental());
        QCOMPARE(job->syncToken(), QStringLiteral("next-token"));
        const auto items = job->items();
        QCOMPARE(items.count(), events.count());
        for (int i = 0; i < events.count(); ++i) {
            const auto returnedEvent = items.at(i).dynamicCast<Event>();
            const auto expectedEvent = events.at(i);
            QVERIFY(returnedEvent);
            QCOMPARE(*returnedEvent, *expectedEvent);
        }
    }

    void testIncrementalSync_data()
    {
        QTest::addColumn<bool>("expired");
        QTest::newRow("incremental") << false;
        QTest::newRow("expired on second page") << true;
    }

    void testIncrementalSync()
    {
        QFETCH(bool, expired);
        auto first = scenarioFromFile(QFINDTESTDATA("data/events_fetch_page1_request.txt"), QFINDTESTDATA("data/events_fetch_page1_response.txt"));
        auto second = scenarioFromFile(QFINDTESTDATA("data/events_fetch_page2_request.txt"), QFINDTESTDATA("data/events_fetch_page2_response.txt"));
        for (auto *scenario : {&first, &second}) {
            auto query = scenario->requestUrl.query();
            query.replace(QStringLiteral("eventTypes=default"), QStringLiteral("syncToken=old-token&eventTypes=default"));
            scenario->requestUrl.setQuery(query);
        }
        auto factory = FakeNetworkAccessManagerFactory::get();
        if (expired) {
            auto gone = second;
            gone.responseCode = KGAPI2::Gone;
            gone.responseData = "{}";
            second.requestUrl.setQuery(first.requestUrl.query().replace(QStringLiteral("syncToken=old-token"), QStringLiteral("timeMin=1970-01-01T00:00:01Z")));
            factory->setScenarios({first, gone, second});
        } else {
            factory->setScenarios({first, second});
        }

        auto account = AccountPtr::create(QStringLiteral("MockAccount"), QStringLiteral("MockToken"));
        auto job = new EventFetchJob(QStringLiteral("MockAccount"), account);
        job->setFetchBirthdays(true);
        job->setTimeMin(1);
        job->setSyncToken(QStringLiteral("old-token"));
        QVERIFY(execJob(job));
        QCOMPARE(job->error(), KGAPI2::NoError);
        QCOMPARE(job->isIncremental(), !expired);
        QCOMPARE(job->syncToken(), QStringLiteral("next-token"));
        QCOMPARE(job->items().size(), expired ? 1 : 2);
    }

    void testGoogleMeet()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"conferenceData\":{\"entryPoints\":["
            "{\"entryPointType\":\"phone\",\"uri\":\"tel:+123\"},"
            "{\"entryPointType\":\"video\",\"uri\":\"https://meet.google.com/abc-defg-hij\"}]}}");
        QVERIFY(event);
        QCOMPARE(event->url(), QUrl(QStringLiteral("https://meet.google.com/abc-defg-hij")));
        QCOMPARE(event->hangoutLink(), event->url().toString());
        QCOMPARE(event->conferences().size(), 1);
        QCOMPARE(event->conferences().constFirst().uri(), event->url());

        const auto direct = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"hangoutLink\":\"https://meet.google.com/abc-defg-hij\"}");
        QVERIFY(direct);
        QCOMPARE(direct->url(), event->url());

        const auto other = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"hangoutLink\":\"https://meet.google.com@example.org/\"}");
        QVERIFY(other);
        QVERIFY(other->url().isEmpty());
        QVERIFY(other->conferences().isEmpty());
    }

    void testCalendarTimeZone()
    {
        FeedData feed;
        const auto events = CalendarService::parseEventJSONFeed(
            "{\"kind\":\"calendar#events\",\"timeZone\":\"America/New_York\",\"items\":[{"
            "\"start\":{\"dateTime\":\"2026-07-01T16:00:00-03:00\"},"
            "\"end\":{\"dateTime\":\"2026-07-01T16:00:00\",\"timeZone\":\"America/New_York\"},"
            "\"originalStartTime\":{\"dateTime\":\"2026-07-01T19:00:00Z\"}}]}",
            feed);
        QCOMPARE(events.size(), 1);
        const auto event = events.constFirst().dynamicCast<Event>();
        QCOMPARE(event->dtStart().timeZone(), QTimeZone("America/New_York"));
        QCOMPARE(event->dtStart().time(), QTime(15, 0));
        QCOMPARE(event->dtEnd().time(), QTime(16, 0));
        QCOMPARE(event->recurrenceId(), event->dtStart());
    }

    void testTimedRecurrenceDates()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"start\":{\"dateTime\":\"2026-03-01T10:00:00\",\"timeZone\":\"America/New_York\"},"
            "\"end\":{\"dateTime\":\"2026-03-01T11:00:00\",\"timeZone\":\"America/New_York\"},"
            "\"recurrence\":[\"RRULE:FREQ=DAILY\",\"EXDATE;TZID=America/New_York:20260302T100000,20260309T100000\","
            "\"EXDATE:20260310T140000Z\",\"RDATE:20260311T180000Z\",\"RDATE;VALUE=PERIOD:20260312T180000Z/PT1H\"]}");
        QVERIFY(event);
        const auto recurrence = event->recurrence();
        QCOMPARE(recurrence->exDateTimes().size(), 3);
        QVERIFY(recurrence->exDates().isEmpty());
        QCOMPARE(recurrence->rDateTimes().size(), 2);
        const auto result = QJsonDocument::fromJson(CalendarService::eventToJSON(event)).toVariant().toMap();
        const auto rules = result.value(QStringLiteral("recurrence")).toStringList();
        QVERIFY(rules.contains(QStringLiteral("EXDATE:20260302T150000Z,20260309T140000Z,20260310T140000Z")));
        QVERIFY(rules.contains(QStringLiteral("RDATE:20260311T180000Z")));
        QVERIFY(rules.contains(QStringLiteral("RDATE;VALUE=PERIOD:20260312T180000Z/20260312T190000Z")));
    }

    void testAllDayRecurrenceDates()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"start\":{\"date\":\"2026-03-01\"},\"end\":{\"date\":\"2026-03-02\"},"
            "\"recurrence\":[\"RRULE:FREQ=WEEKLY\",\"RDATE;VALUE=DATE:20260305\",\"RDATE;VALUE=DATE:20260306\",\"EXDATE;VALUE=DATE:20260308\"]}");
        QVERIFY(event);
        const auto result = QJsonDocument::fromJson(CalendarService::eventToJSON(event)).toVariant().toMap();
        const auto rules = result.value(QStringLiteral("recurrence")).toStringList();
        QVERIFY(rules.contains(QStringLiteral("RDATE;VALUE=DATE:20260305,20260306")));
        QVERIFY(rules.contains(QStringLiteral("EXDATE;VALUE=DATE:20260308")));
    }

    void testCancelledInstances()
    {
        FeedData feed;
        const auto events = CalendarService::parseEventJSONFeed(
            "{\"kind\":\"calendar#events\",\"timeZone\":\"America/New_York\",\"items\":["
            "{\"id\":\"one\",\"status\":\"cancelled\",\"recurringEventId\":\"series\","
            "\"originalStartTime\":{\"dateTime\":\"2026-07-01T19:00:00Z\"}},"
            "{\"id\":\"two\",\"status\":\"cancelled\",\"recurringEventId\":\"holiday\","
            "\"originalStartTime\":{\"date\":\"2026-07-02\"}}]}",
            feed);
        QCOMPARE(events.size(), 2);
        const auto timed = events.at(0).dynamicCast<Event>();
        QVERIFY(timed->deleted());
        QCOMPARE(timed->recurringEventId(), QStringLiteral("series"));
        QCOMPARE(timed->recurrenceId().toUTC(), QDateTime(QDate(2026, 7, 1), QTime(19, 0), QTimeZone::UTC));
        QVERIFY(!timed->allDay());
        const auto allDay = events.at(1).dynamicCast<Event>();
        QVERIFY(allDay->deleted());
        QVERIFY(allDay->allDay());
        QCOMPARE(allDay->recurringEventId(), QStringLiteral("holiday"));
        QCOMPARE(allDay->recurrenceId().date(), QDate(2026, 7, 2));
    }

    void testAnniversary()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"id\":\"anniversary\",\"eventType\":\"birthday\","
            "\"birthdayProperties\":{\"type\":\"anniversary\",\"contact\":\"people/c123\"},"
            "\"recurrence\":[\"RRULE:FREQ=YEARLY\"],"
            "\"start\":{\"date\":\"2026-04-20\"},\"end\":{\"date\":\"2026-04-21\"}}");
        QVERIFY(event);
        QCOMPARE(event->eventType(), Event::EventType::Birthday);
        QCOMPARE(CalendarService::eventTypeToString(event->eventType()), QStringLiteral("birthday"));
        QVERIFY(event->recurs());
        const KCalendarCore::Event stored(*event);
        const auto copy = EventPtr::create(stored);
        QCOMPARE(copy->birthdayProperties().value(QStringLiteral("type")).toString(), QStringLiteral("anniversary"));
        QCOMPARE(copy->birthdayProperties().value(QStringLiteral("contact")).toString(), QStringLiteral("people/c123"));
        const auto patch = QJsonDocument::fromJson(CalendarService::eventToJSON(copy)).object();
        QCOMPARE(patch.keys(), QStringList({QStringLiteral("reminders"), QStringLiteral("summary")}));
    }

    void testStandaloneBirthday()
    {
        const auto event = CalendarService::JSONToEvent(
            "{\"kind\":\"calendar#event\",\"eventType\":\"birthday\",\"birthdayProperties\":{\"type\":\"birthday\"},"
            "\"start\":{\"date\":\"2026-04-20\"},\"end\":{\"date\":\"2026-04-21\"}}");
        QVERIFY(event);
        const auto patch = QJsonDocument::fromJson(CalendarService::eventToJSON(event)).object();
        QVERIFY(patch.contains(QStringLiteral("start")));
        QVERIFY(patch.contains(QStringLiteral("end")));
        QVERIFY(!patch.contains(QStringLiteral("birthdayProperties")));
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
