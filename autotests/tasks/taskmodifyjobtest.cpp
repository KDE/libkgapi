/*
 * SPDX-FileCopyrightText: 2018 Daniel Vrátil <dvratil@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
 */

#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QTest>
#include <QTimeZone>

#include "fakenetworkaccessmanagerfactory.h"
#include "taskstestutils.h"
#include "testutils.h"

#include "account.h"
#include "task.h"
#include "taskmodifyjob.h"
#include "tasksservice.h"
#include "types.h"

using namespace KGAPI2;

Q_DECLARE_METATYPE(QList<FakeNetworkAccessManager::Scenario>)
Q_DECLARE_METATYPE(KGAPI2::TasksList)

class TaskModifyJobTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase()
    {
        NetworkAccessManagerFactory::setFactory(new FakeNetworkAccessManagerFactory);
    }

    void testCompletionWithoutTimestamp()
    {
        const auto task = TaskPtr::create();
        task->setCompleted(true);
        auto json = QJsonDocument::fromJson(TasksService::taskToJSON(task)).object();
        QCOMPARE(json.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QVERIFY(!json.contains(QStringLiteral("completed")));

        task->setCompleted(false);
        json = QJsonDocument::fromJson(TasksService::taskToJSON(task)).object();
        QCOMPARE(json.value(QStringLiteral("status")).toString(), QStringLiteral("needsAction"));

        task->setPercentComplete(100);
        json = QJsonDocument::fromJson(TasksService::taskToJSON(task)).object();
        QCOMPARE(json.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    }

    void testDateOnlyDue()
    {
        const auto task = TaskPtr::create();
        const QDate date(2026, 4, 20);
        task->setAllDay(true);
        task->setDtDue(date.startOfDay(QTimeZone("Asia/Tokyo")));
        const auto json = TasksService::taskToJSON(task);
        QCOMPARE(QJsonDocument::fromJson(json).object().value(QStringLiteral("due")).toString(), QStringLiteral("2026-04-20T00:00:00.000Z"));
        const auto result = TasksService::JSONToTask(json);
        QVERIFY(result);
        QVERIFY(result->allDay());
        QCOMPARE(result->dtDue(), date.startOfDay());
    }

    void testModify_data()
    {
        QTest::addColumn<QList<FakeNetworkAccessManager::Scenario>>("scenarios");
        QTest::addColumn<TasksList>("tasks");

        QTest::newRow("change task") << QList<FakeNetworkAccessManager::Scenario>{
            scenarioFromFile(QFINDTESTDATA("data/task1_modify_request.txt"), QFINDTESTDATA("data/task1_modify_response.txt")),
        } << TasksList{taskFromFile(QFINDTESTDATA("data/task1.json"))};

        QTest::newRow("batch modify") << QList<FakeNetworkAccessManager::Scenario>{scenarioFromFile(QFINDTESTDATA("data/task1_modify_request.txt"),
                                                                                                    QFINDTESTDATA("data/task1_modify_response.txt")),
                                                                                   scenarioFromFile(QFINDTESTDATA("data/task2_modify_request.txt"),
                                                                                                    QFINDTESTDATA("data/task2_modify_response.txt"))}
                                      << TasksList{taskFromFile(QFINDTESTDATA("data/task1.json")), taskFromFile(QFINDTESTDATA("data/task2.json"))};
    }

    void testModify()
    {
        QFETCH(QList<FakeNetworkAccessManager::Scenario>, scenarios);
        QFETCH(TasksList, tasks);

        FakeNetworkAccessManagerFactory::get()->setScenarios(scenarios);

        auto account = AccountPtr::create(QStringLiteral("MockAccount"), QStringLiteral("MockToken"));
        TaskModifyJob *job = nullptr;
        if (tasks.count() == 1) {
            job = new TaskModifyJob(tasks.at(0), QStringLiteral("MockAccount"), account);
        } else {
            job = new TaskModifyJob(tasks, QStringLiteral("MockAccount"), account);
        }
        QVERIFY(execJob(job));
        const auto items = job->items();
        QCOMPARE(items.count(), tasks.count());
        for (int i = 0; i < tasks.count(); ++i) {
            const auto returnedTask = items.at(i).dynamicCast<Task>();
            QVERIFY(returnedTask);
            // Not provided by the API, defaults to the current time
            returnedTask->setCreated(tasks.at(i)->created());
            QCOMPARE(*returnedTask, *tasks.at(i));
        }
    }
};

QTEST_GUILESS_MAIN(TaskModifyJobTest)

#include "taskmodifyjobtest.moc"
