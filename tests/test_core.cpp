#include <QtTest>

#include "core/exporter.h"
#include "core/uninstaller.h"
#include "core/winutil.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

using namespace un;

// CI/本地都在可写的构建目录里跑；不使用 QTemporaryDir 的随机 ACL，
// 避免受限令牌环境下子进程写不进去。
static QString makeWorkDir(const QString &prefix)
{
    const QString dir = QDir::currentPath() + QLatin1Char('/') + prefix
                        + QLatin1Char('-') + QString::number(QCoreApplication::applicationPid());
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return dir;
}

class CoreTests : public QObject {
    Q_OBJECT

private slots:
    void pathGuards();
    void pathUnder();
    void tokenNormalization();
    void commandLineSplitting();
    void buildPlanGuards();
    void buildPlanStore();
    void installState();
    void csvEscaping();
    void bytesFormat();
};

void CoreTests::pathGuards()
{
    QVERIFY(isDangerousPath(QString()));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\")));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\Windows")));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\Windows\\System32")));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\Windows.old")));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\Program Files")));
    QVERIFY(isDangerousPath(QStringLiteral("C:\\Program Files\\Common Files")));
    QVERIFY(isDangerousPath(QStringLiteral("\\\\server\\share")));
    QVERIFY(!isDangerousPath(QStringLiteral("C:\\Program Files\\CleveilReviewApp")));

    // 8.3 短名在部分卷上被禁用；只有确实存在时才验证别名展开。
    if (QFileInfo::exists(QStringLiteral("C:\\PROGRA~1")))
        QVERIFY(isDangerousPath(QStringLiteral("C:\\PROGRA~1")));
}

void CoreTests::pathUnder()
{
    QVERIFY(isPathUnder(QStringLiteral("C:\\App\\sub\\x.exe"), QStringLiteral("C:\\App")));
    QVERIFY(isPathUnder(QStringLiteral("C:\\App"), QStringLiteral("C:\\App")));
    QVERIFY(!isPathUnder(QStringLiteral("C:\\App2\\x.exe"), QStringLiteral("C:\\App")));
    QVERIFY(isPathUnder(QStringLiteral("c:\\app\\x.exe"), QStringLiteral("C:\\APP")));
}

void CoreTests::tokenNormalization()
{
    QCOMPARE(normalizeToken(QStringLiteral("Google Chrome (64-bit)")),
             QStringLiteral("googlechrome"));
    QCOMPARE(normalizeToken(QStringLiteral("Notepad++")), QStringLiteral("notepad"));
}

void CoreTests::commandLineSplitting()
{
    QString program;
    QStringList args;
    QVERIFY(Uninstaller::splitCommandLine(
        QStringLiteral("\"C:\\Program Files\\App\\uninst.exe\" /S /NORESTART"),
        &program, &args));
    QCOMPARE(program, QStringLiteral("C:\\Program Files\\App\\uninst.exe"));
    QCOMPARE(args, QStringList({QStringLiteral("/S"), QStringLiteral("/NORESTART")}));
}

void CoreTests::buildPlanGuards()
{
    InstalledApp whitelisted;
    whitelisted.type = PackageType::Msi;
    whitelisted.name = QStringLiteral("Shared Runtime");
    whitelisted.whitelistBlocked = true;
    whitelisted.uninstallString = QStringLiteral("msiexec.exe /X{00000000-0000-0000-0000-000000000000}");
    QVERIFY(!Uninstaller::buildPlan(whitelisted, false).valid);

    InstalledApp heuristic;
    heuristic.type = PackageType::Portable;
    heuristic.name = QStringLiteral("Portable");
    heuristic.heuristic = true;
    QVERIFY(!Uninstaller::buildPlan(heuristic, false).valid);

    InstalledApp service;
    service.type = PackageType::Service;
    service.name = QStringLiteral("SomeService");
    service.productCode = QStringLiteral("SomeService");
    QVERIFY(!Uninstaller::buildPlan(service, false).valid);
}

void CoreTests::buildPlanStore()
{
    if (powershellPath().isEmpty())
        QSKIP("Windows PowerShell not available");

    InstalledApp store;
    store.type = PackageType::Store;
    store.name = QStringLiteral("Store App");
    store.productCode = QStringLiteral("Microsoft.Foo_1.0.0.0_x64__8wekyb3d8bbwe");
    store.uninstallString = QStringLiteral("Remove-AppxPackage Microsoft.Foo_1.0.0.0_x64__8wekyb3d8bbwe");

    const UninstallPlan plan = Uninstaller::buildPlan(store, false);
    QVERIFY(plan.valid);
    QVERIFY(plan.program.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive));
    QVERIFY(plan.arguments.join(QLatin1Char(' ')).contains(QStringLiteral("Remove-AppxPackage")));
}

void CoreTests::installState()
{
    InstalledApp app;
    app.type = PackageType::Exe;
    app.name = QStringLiteral("NoSuchApp");

    app.installLocation = QDir::currentPath() + QStringLiteral("/cleveil-no-such-dir-987654321");
    QVERIFY(appInstallState(app) == InstallState::Removed);

    // 空目录按 Removed 处理（卸载器只留下空壳目录）。
    const QString emptyDir = makeWorkDir(QStringLiteral("cleveil-empty"));
    app.installLocation = emptyDir;
    QVERIFY(appInstallState(app) == InstallState::Removed);

    // 目录里还有文件 -> 无法确认，必须返回 Unknown。
    const QString usedDir = makeWorkDir(QStringLiteral("cleveil-used"));
    QFile marker(usedDir + QStringLiteral("/marker.txt"));
    QVERIFY(marker.open(QIODevice::WriteOnly));
    marker.write("x");
    marker.close();
    app.installLocation = usedDir;
    QVERIFY(appInstallState(app) == InstallState::Unknown);

    QDir(emptyDir).removeRecursively();
    QDir(usedDir).removeRecursively();
}

void CoreTests::csvEscaping()
{
    const QString dir = makeWorkDir(QStringLiteral("cleveil-csv"));
    const QString file = dir + QStringLiteral("/out.csv");

    InstalledApp app;
    app.name = QStringLiteral("=1+1");
    app.publisher = QStringLiteral("a,b");
    app.uninstallString = QStringLiteral("\"C:\\A B\\u.exe\"");

    QVector<InstalledApp> apps;
    apps << app;

    QString error;
    QVERIFY2(Exporter::exportCsv(apps, file, &error), qPrintable(error));

    QFile f(file);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray data = f.readAll();
    QVERIFY(data.startsWith("\xEF\xBB\xBF"));
    QVERIFY(data.contains("'=1+1"));
    QVERIFY(data.contains("\"a,b\""));

    QDir(dir).removeRecursively();
}

void CoreTests::bytesFormat()
{
    QCOMPARE(formatBytes(0), QStringLiteral("0 B"));
    QCOMPARE(formatBytes(1024), QStringLiteral("1 KB"));
    QCOMPARE(formatBytes(-1), QStringLiteral("未知"));
}

QTEST_GUILESS_MAIN(CoreTests)

#include "test_core.moc"
