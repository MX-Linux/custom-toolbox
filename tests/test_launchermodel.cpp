#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QTranslator>

#include <algorithm>
#include <csignal>
#include <pwd.h>
#include <unistd.h>

#include "common.h"
#include "launchermodel.h"
#include "launcherparser.h"

class TestLauncherModel : public QObject
{
    Q_OBJECT

private slots:
    void filtersAndExposesLauncherRoles();
    void filtersCategoryNamedLikeAggregate();
    void escapesAutostartExec_data();
    void escapesAutostartExec();
    void appImageAutostart();
    void autostartLocation_data();
    void autostartLocation();
    void readsLayoutSettings_data();
    void readsLayoutSettings();
    void launchesInDesktopWorkingDirectory_data();
    void launchesInDesktopWorkingDirectory();
    void handlesAbsolutePkexecExitCodes_data();
    void handlesAbsolutePkexecExitCodes();
    void neverResolvesInvokingUserToRoot();
    void runsTerminalEntriesInAvailableTerminal_data();
    void runsTerminalEntriesInAvailableTerminal();
    void runsRootTerminalsFromSystemDirectories();
    void tracksLaunchersPerWorkingDirectory();
    void leavesTrackedLaunchersRunningOnExit();
    void releasesTrackedLauncherThatFailsToStartOnExit();
    void leavesTargetAutostartWhenOpeningSymlink();
    void keepsAutostartAcrossSymlinkRetarget();
    void leavesTargetLegacyAutostartWhenOpeningSymlink();
    void decodesDesktopEntryStrings();
    void resolvesLiteralDesktopName_data();
    void resolvesLiteralDesktopName();
    void triesDistinctDesktopIdsForExecutable_data();
    void triesDistinctDesktopIdsForExecutable();
    void distinguishesShortDesktopNamesFromExecutables();
    void appliesDesktopIdOverrideToFilename_data();
    void appliesDesktopIdOverrideToFilename();
    void reloadsEditedDesktopFile();
    void reloadsWhenOnlyEntryIsUnhidden();
    void reloadsWhenRemovedDesktopFileReturns_data();
    void reloadsWhenRemovedDesktopFileReturns();
    void restoresPreferredDesktopAfterFallback();
};

namespace
{
bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QFile::WriteOnly | QFile::Truncate) && file.write(contents) == contents.size();
}

QString sourceHash(const QString &path)
{
    return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
}
} // namespace

void TestLauncherModel::filtersAndExposesLauncherRoles()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", (directory.path() + QStringLiteral("/share")).toUtf8());

    const QString applications = directory.path() + QStringLiteral("/share/applications");
    QVERIFY(QDir().mkpath(applications));
    QFile desktopFile(applications + QStringLiteral("/sample.desktop"));
    QVERIFY(desktopFile.open(QFile::WriteOnly | QFile::Text));
    QTextStream desktop(&desktopFile);
    desktop << "[Desktop Entry]\nType=Application\nName=Sample Tool\nComment=A test launcher\n"
               "Icon=applications-utilities\nExec=/bin/sleep 0.2\nTerminal=false\n";
    desktopFile.close();

    const QString listPath = directory.path() + QStringLiteral("/model.list");
    QFile listFile(listPath);
    QVERIFY(listFile.open(QFile::WriteOnly | QFile::Text));
    QTextStream list(&listFile);
    list << "Name=Model Test\nComment=Model description\nCategory=First\n"
            "sample alias 'First Alias'\nCategory=Second\nsample alias 'Second Alias'\n";
    listFile.close();

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    LauncherIconProvider iconProvider;
    LauncherModel model(parser, listPath, iconProvider);

    QCOMPARE(model.title(), QStringLiteral("Model Test"));
    QCOMPARE(model.description(), QStringLiteral("Model description"));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.categories(), QStringList({QStringLiteral("All launchers"), QStringLiteral("First"),
                                               QStringLiteral("Second")}));
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("First Alias"));
    QVERIFY(model.data(model.index(0), LauncherModel::IconSourceRole).toString().startsWith(
        QStringLiteral("image://launchericons/")));

    model.setSearch(QStringLiteral("second"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::CategoryRole).toString(), QStringLiteral("Second"));

    model.setSearch({});
    model.setSelectedCategoryIndex(1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("First Alias"));

    model.setSearch(QStringLiteral("  Second Alias  "));
    QCOMPARE(model.search(), QStringLiteral("Second Alias"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Second Alias"));
    model.setSearch(QStringLiteral(" \t "));
    QVERIFY(model.search().isEmpty());
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("First Alias"));

    model.setSelectedCategoryIndex(0);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
    model.launch(model.data(model.index(1), LauncherModel::SourceIndexRole).toInt());
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.constFirst().at(0).toString(), QStringLiteral("Launcher already running"));

    QTest::qWait(600);
    model.launch(model.data(model.index(1), LauncherModel::SourceIndexRole).toInt());
    QCOMPARE(errors.count(), 1);
}

void TestLauncherModel::filtersCategoryNamedLikeAggregate()
{
    class Translator final : public QTranslator
    {
        bool isEmpty() const override { return false; }
        QString translate(const char *context, const char *source, const char *, int) const override
        {
            return QLatin1String(context) == QLatin1String("MainWindow") && QLatin1String(source) == QLatin1String("All launchers")
                       ? QStringLiteral("Tous") : QString();
        }
    } translator;
    QVERIFY(QCoreApplication::installTranslator(&translator));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString listPath = directory.filePath("categories.list");
    const QByteArray collision = "Category=Tous\n/bin/true alias Widget\n";
    const QByteArray other = "Category=Other\n/bin/false alias Other\n";
    QVERIFY(writeFile(listPath, collision + other));
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.categories(), QStringList({"Tous", "Tous", "Other"}));
    model.setSelectedCategoryIndex(1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Widget"));
    model.setSelectedCategoryIndex(0);
    QCOMPARE(model.rowCount(), 2);

    model.setSelectedCategoryIndex(1);
    QVERIFY(writeFile(listPath, other + collision));
    QTRY_COMPARE(model.selectedCategoryIndex(), 2);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Widget"));
    QVERIFY(writeFile(listPath, other));
    QTRY_COMPARE(model.selectedCategoryIndex(), 0);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Other"));
}

void TestLauncherModel::escapesAutostartExec_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::newRow("invalid-field-code") << "100%tools.list";
    QTest::newRow("valid-field-code") << "tools%f.list";
    QTest::newRow("reserved-characters") << QString("tools \\\"$PATH`name`.list");
    QTest::newRow("whitespace-escapes") << QString("tools\n\r\t.list");
}

void TestLauncherModel::escapesAutostartExec()
{
    QFETCH(QString, fileName);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
    const auto restoreConfig = qScopeGuard([&] {
        if (previousConfig.isNull()) {
            qunsetenv("XDG_CONFIG_HOME");
        } else {
            qputenv("XDG_CONFIG_HOME", previousConfig);
        }
    });
    qunsetenv("XDG_CONFIG_HOME");
    const QString listPath = directory.filePath(fileName);
    QFile listFile(listPath);
    QVERIFY(listFile.open(QFile::WriteOnly));
    QVERIFY(listFile.write("Name=Autostart Test\nCategory=Utilities\n/bin/true\n") > 0);
    listFile.close();

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    LauncherIconProvider iconProvider;
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherModel model(parser, listPath, iconProvider);
    QCOMPARE(model.rowCount(), 1);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.setStartupEnabled(true);
    QCOMPARE(errors.count(), 0);
    QVERIFY(model.startupEnabled());

    const QDir autostart(directory.filePath(".config/autostart"));
    const QStringList entries = autostart.entryList({"*.desktop"}, QDir::Files);
    QCOMPARE(entries.size(), 1);
    QFile desktopFile(autostart.filePath(entries.first()));
    QVERIFY(desktopFile.open(QFile::ReadOnly));
    const QString text = QString::fromUtf8(desktopFile.readAll());
    const QString exec = LauncherParser::extractLocalizedValue(text, "Exec", "en_US");
    QString program;
    QStringList arguments;
    QVERIFY(LauncherParser::parseDesktopExec(exec, "Autostart Test", "", desktopFile.fileName(),
                                             &program, &arguments));
    QCOMPARE(program, "custom-toolbox");
    QCOMPARE(arguments, QStringList {listPath});
}

void TestLauncherModel::appImageAutostart()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray config = qgetenv("XDG_CONFIG_HOME");
    const QByteArray data = qgetenv("XDG_DATA_HOME");
    const auto restore = qScopeGuard([&] {
        config.isNull() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", config);
        data.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", data);
    });
    qputenv("XDG_CONFIG_HOME", directory.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("app data").toUtf8());
    const QString program = directory.filePath("My %f $Tools.AppImage");
    QVERIFY(writeFile(program, "#!/bin/sh\n"));
    QVERIFY(QFile::setPermissions(program, QFile::ReadOwner | QFile::ExeOwner));
    const QDir startup(directory.filePath("config/autostart"));
    const QString list = "/etc/custom-toolbox/example.list";
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    const auto makeBundle = [&](const QString &mount) {
        return QDir().mkpath(mount + "/etc/custom-toolbox")
               && writeFile(mount + list, "Name=Tools\nCategory=Utilities\n/bin/true\n");
    };
    const QString first = directory.filePath("mount1");
    QVERIFY(makeBundle(first));
    LauncherIconProvider icons;
    LauncherModel unavailable(parser, first + list, icons, nullptr, LauncherModel::AppImage {first, {}});
    QVERIFY(!unavailable.startupVisible());
    unavailable.setStartupEnabled(true);
    QVERIFY(!unavailable.startupEnabled());
    QString persistent;
    {
        LauncherModel model(parser, first + list, icons, nullptr, LauncherModel::AppImage {first, program});
        QVERIFY(model.startupVisible());
        model.setStartupEnabled(true);
        QVERIFY(model.startupEnabled());
        const auto entries = startup.entryList({"*.desktop"}, QDir::Files);
        QCOMPARE(entries.size(), 1);
        QFile entry(startup.filePath(entries.first()));
        QVERIFY(entry.open(QIODevice::ReadOnly));
        const auto exec = LauncherParser::extractLocalizedValue(QString::fromUtf8(entry.readAll()), "Exec", "en_US");
        QString command;
        QStringList args;
        QVERIFY(LauncherParser::parseDesktopExec(exec, {}, {}, entry.fileName(), &command, &args));
        QCOMPARE(command, program);
        QCOMPARE(args.size(), 1);
        persistent = args.first();
        QVERIFY(persistent.startsWith(directory.filePath("app data/")));
        QCOMPARE(entries.first(), "custom-toolbox-" + sourceHash(persistent).left(16) + ".desktop");
    }
    QVERIFY(QDir(first).removeRecursively());
    QVERIFY(writeFile(persistent, "Name=Edited\nCategory=Utilities\n/bin/true\n"));
    const QString second = directory.filePath("mount2");
    QVERIFY(makeBundle(second));
    LauncherModel reopened(parser, second + list, icons, nullptr, LauncherModel::AppImage {second, program});
    QCOMPARE(reopened.title(), QStringLiteral("Edited"));
    QVERIFY(reopened.startupEnabled());
    const QString updated = directory.filePath("Tools-2.AppImage");
    QVERIFY(QFile::rename(program, updated));
    LauncherModel moved(parser, second + list, icons, nullptr, LauncherModel::AppImage {second, updated});
    QVERIFY(moved.startupEnabled());
    QFile entry(startup.filePath("custom-toolbox-" + sourceHash(persistent).left(16) + ".desktop"));
    QVERIFY(entry.open(QIODevice::ReadOnly));
    QVERIFY(entry.readAll().contains(updated.toUtf8()));
    entry.close();
    moved.setStartupEnabled(false);
    QVERIFY(!entry.exists());

    LauncherModel native(parser, persistent, icons);
    native.setStartupEnabled(true);
    QVERIFY(native.startupEnabled());
    const QByteArray searchPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", searchPath); });
    qputenv("PATH", directory.path().toUtf8());
    const QString installed = directory.filePath("custom-toolbox");
    QVERIFY(QFile::copy(updated, installed));
    LauncherModel shared(parser, persistent, icons, nullptr, LauncherModel::AppImage {second, updated});
    QVERIFY(shared.startupEnabled());
    QVERIFY(entry.open(QIODevice::ReadOnly));
    QVERIFY(entry.readAll().contains("Exec=custom-toolbox "));
    entry.close();
    QVERIFY(QFile::remove(installed));
    LauncherModel migrated(parser, persistent, icons, nullptr, LauncherModel::AppImage {second, updated});
    QVERIFY(migrated.startupEnabled());
    QVERIFY(entry.open(QIODevice::ReadOnly));
    QVERIFY(entry.readAll().contains(updated.toUtf8()));
    entry.close();
    migrated.setStartupEnabled(false);
    QVERIFY(startup.entryList({"*.desktop"}, QDir::Files).isEmpty());
}

void TestLauncherModel::autostartLocation_data()
{
    QTest::addColumn<bool>("customConfig");
    QTest::addColumn<bool>("legacy");
    QTest::newRow("default-create") << false << false;
    QTest::newRow("custom-create") << true << false;
    QTest::newRow("default-migrate") << false << true;
    QTest::newRow("custom-migrate") << true << true;
}

void TestLauncherModel::autostartLocation()
{
    QFETCH(bool, customConfig);
    QFETCH(bool, legacy);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
    const auto restoreConfig = qScopeGuard([&] {
        if (previousConfig.isNull()) {
            qunsetenv("XDG_CONFIG_HOME");
        } else {
            qputenv("XDG_CONFIG_HOME", previousConfig);
        }
    });
    qputenv("HOME", directory.path().toUtf8());
    const QString config = directory.filePath(customConfig ? "custom config" : ".config");
    if (customConfig) {
        qputenv("XDG_CONFIG_HOME", config.toUtf8());
    } else {
        qunsetenv("XDG_CONFIG_HOME");
    }
    const QString listPath = directory.filePath("tools.list");
    QFile listFile(listPath);
    QVERIFY(listFile.open(QFile::WriteOnly));
    QVERIFY(listFile.write("Name=Tools\nCategory=Utilities\n/bin/true\n") > 0);
    listFile.close();
    const QDir autostart(config + "/autostart");
    const QString legacyPath = autostart.filePath("tools.desktop");
    if (legacy) {
        QVERIFY(QDir().mkpath(autostart.path()));
        QFile legacyFile(legacyPath);
        QVERIFY(legacyFile.open(QFile::WriteOnly));
        QVERIFY(legacyFile.write(("[Desktop Entry]\nExec=custom-toolbox " + listPath + "\n").toUtf8()) > 0);
    }

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider iconProvider;
    LauncherModel model(parser, listPath, iconProvider);
    QCOMPARE(model.startupEnabled(), legacy);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.setStartupEnabled(true);
    QCOMPARE(errors.count(), 0);
    QVERIFY(model.startupEnabled());
    QVERIFY(!QFile::exists(legacyPath));
    QCOMPARE(autostart.entryList({"custom-toolbox-*.desktop"}, QDir::Files).size(), 1);
    if (customConfig) {
        QVERIFY(!QDir(directory.filePath(".config/autostart")).exists());
    }

    LauncherIconProvider reopenedIcons;
    LauncherModel reopened(parser, listPath, reopenedIcons);
    QVERIFY(reopened.startupEnabled());
    QSignalSpy reopenedErrors(&reopened, &LauncherModel::errorOccurred);
    reopened.setStartupEnabled(false);
    QCOMPARE(reopenedErrors.count(), 0);
    QVERIFY(!reopened.startupEnabled());
    QVERIFY(autostart.entryList({"*.desktop"}, QDir::Files).isEmpty());
}

void TestLauncherModel::readsLayoutSettings_data()
{
    QTest::addColumn<QVariantMap>("config");
    QTest::addColumn<QList<int>>("expected");
    QTest::newRow("defaults") << QVariantMap() << QList<int> {720, 560, 0, 0};
    QTest::newRow("configured")
        << QVariantMap {{"min_width", 840}, {"min_height", 640}, {"icon_size", 64}, {"fixed_number_columns", 3}}
        << QList<int> {840, 640, 64, 3};
    QTest::newRow("minimums")
        << QVariantMap {{"min_width", 100}, {"min_height", -1}, {"icon_size", -2}, {"fixed_number_columns", -3}}
        << QList<int> {300, 300, 0, 0};
    QTest::newRow("invalid")
        << QVariantMap {{"min_width", "bad"}, {"min_height", "bad"}, {"icon_size", "bad"},
                        {"fixed_number_columns", "bad"}}
        << QList<int> {720, 560, 0, 0};
}

void TestLauncherModel::readsLayoutSettings()
{
    QFETCH(QVariantMap, config);
    QFETCH(QList<int>, expected);
    QVERIFY(QDir().mkpath(Config::ConfigDir));
    const auto removeConfig = qScopeGuard([] { QFile::remove(Config::ConfigFile); });
    // Update Qt's shared cache as well as the file: consecutive rows can have
    // identical file sizes and modification timestamps on fast build hosts.
    QSettings settings(Config::ConfigFile, QSettings::NativeFormat);
    settings.clear();
    for (auto it = config.cbegin(); it != config.cend(); ++it) {
        settings.setValue(it.key(), it.value());
    }
    settings.sync();
    QCOMPARE(settings.status(), QSettings::NoError);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString listPath = directory.filePath("layout.list");
    QFile listFile(listPath);
    QVERIFY(listFile.open(QFile::WriteOnly));
    QVERIFY(listFile.write("Name=Layout\nCategory=Utilities\n/bin/true\n") > 0);
    listFile.close();
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.minimumWidth(), expected.at(0));
    QCOMPARE(model.minimumHeight(), expected.at(1));
    QCOMPARE(model.iconSize(), expected.at(2));
    QCOMPARE(model.fixedNumberColumns(), expected.at(3));
}

void TestLauncherModel::launchesInDesktopWorkingDirectory_data()
{
    QTest::addColumn<QByteArray>("exec");
    QTest::addColumn<QByteArray>("listEntry");
    // The program pkexec is asked to authorize, or empty if pkexec is not used.
    QTest::addColumn<QString>("authorized");
    const QByteArray probe = R"(/bin/sh -c "pwd > cwd.txt")";
    QTest::newRow("detached") << probe << QByteArray("cwd-probe") << QString();
    QTest::newRow("root-flag") << probe << QByteArray("cwd-probe root") << QString(getuid() == 0 ? "" : "env");
    QTest::newRow("exec-pkexec") << "pkexec " + probe << QByteArray("cwd-probe") << QString("/bin/sh");
    QTest::newRow("exec-pkexec-terminal-flag")
        << "pkexec " + probe << QByteArray("cwd-probe terminal") << QString("/bin/sh");
}

void TestLauncherModel::launchesInDesktopWorkingDirectory()
{
    QFETCH(QByteArray, exec);
    QFETCH(QByteArray, listEntry);
    if (getuid() == 0 && listEntry.contains("terminal")) {
        QSKIP("a root toolbox takes its terminal from the system directories, not the fake on PATH");
    }
    QFETCH(QString, authorized);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());

    // Stand-ins for pkexec and the terminal. Like the real pkexec, the fake one starts the
    // command in $HOME unless given --keep-cwd; it records the program it would authorize.
    const QString bin = directory.filePath("bin");
    QVERIFY(QDir().mkpath(bin));
    QVERIFY(writeFile(bin + "/pkexec", R"(#!/bin/sh
keep=
while [ $# -gt 0 ]; do
    case "$1" in
        --keep-cwd) keep=1; shift ;;
        --user) shift 2 ;;
        --*) shift ;;
        *) break ;;
    esac
done
printf '%s\n' "$1" > "$HOME/authorized.txt"
[ -n "$keep" ] || cd "$HOME" || exit 1
exec "$@"
)"));
    QVERIFY(writeFile(bin + "/x-terminal-emulator", "#!/bin/sh\n[ \"$1\" = -e ] && shift\nexec \"$@\"\n"));
    for (const char *tool : {"/pkexec", "/x-terminal-emulator"}) {
        QVERIFY(QFile::setPermissions(bin + tool, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    const QByteArray previousPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", previousPath); });
    qputenv("PATH", bin.toUtf8() + ':' + previousPath);
    QCOMPARE(QStandardPaths::findExecutable("pkexec"), bin + "/pkexec");

    const QString applications = directory.filePath("share/applications");
    const QString workDir = directory.filePath("work dir");
    QVERIFY(QDir().mkpath(applications));
    QVERIFY(QDir().mkpath(workDir));
    // Path is a Desktop Entry string, so the space may be written as \s.
    QByteArray path = workDir.toUtf8();
    path.replace(' ', "\\s");
    QVERIFY(writeFile(applications + "/cwd-probe.desktop",
                      "[Desktop Entry]\nType=Application\nName=Cwd Probe\nExec=" + exec + "\nPath=" + path + "\n"));
    const QString listPath = directory.filePath("cwd.list");
    QVERIFY(writeFile(listPath, "Name=Cwd\nCategory=Utilities\n" + listEntry + "\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 1);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());

    QFile output(workDir + "/cwd.txt");
    QTRY_VERIFY(output.exists() && output.size() > 0);
    QVERIFY(output.open(QFile::ReadOnly));
    QCOMPARE(QString::fromUtf8(output.readAll()).trimmed(), QDir(workDir).canonicalPath());
    QFile authorization(directory.filePath("authorized.txt"));
    if (authorized.isEmpty()) {
        QVERIFY(!authorization.exists());
    } else {
        QVERIFY(authorization.open(QFile::ReadOnly));
        QCOMPARE(QString::fromUtf8(authorization.readAll()).trimmed(), authorized);
    }
    QTest::qWait(100);
    QCOMPARE(errors.count(), 0);
}

void TestLauncherModel::handlesAbsolutePkexecExitCodes_data()
{
    QTest::addColumn<int>("exitCode");
    QTest::addColumn<int>("expectedErrors");
    QTest::newRow("cancelled") << 126 << 0;
    QTest::newRow("authorization-error") << 127 << 1;
}

void TestLauncherModel::handlesAbsolutePkexecExitCodes()
{
    QFETCH(int, exitCode);
    QFETCH(int, expectedErrors);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString program = directory.filePath("pkexec");
    QVERIFY(writeFile(program, "#!/bin/sh\nexit " + QByteArray::number(exitCode) + "\n"));
    QVERIFY(QFile::setPermissions(program, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const QString entry = directory.filePath("absolute.desktop");
    QVERIFY(writeFile(entry, "[Desktop Entry]\nType=Application\nName=Test\nExec=\"" + program.toUtf8() + "\"\n"));
    const QString list = directory.filePath("absolute.list");
    QVERIFY(writeFile(list, "Category=Tools\n" + entry.toUtf8() + "\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, list, icons);
    QCOMPARE(model.rowCount(), 1);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.launch(0);
    auto *process = model.findChild<QProcess *>();
    QVERIFY(process);
    QSignalSpy finished(process, &QProcess::finished);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(errors.count(), expectedErrors);
}

void TestLauncherModel::neverResolvesInvokingUserToRoot()
{
    if (getuid() == 0) {
        QSKIP("needs a non-root account to stand in for the invoking user");
    }
    const passwd *self = getpwuid(getuid());
    QVERIFY(self);
    // Copy the name: later passwd lookups may overwrite getpwuid()'s static storage.
    const QByteArray selfLogin(self->pw_name);
    const QString selfName = QString::fromLocal8Bit(selfLogin);
    const QByteArray selfUid = QByteArray::number(getuid());

    const QList<QByteArray> variables {"PKEXEC_UID", "SUDO_UID", "SUDO_USER"};
    QList<QByteArray> previous;
    for (const QByteArray &variable : variables) {
        previous.append(qgetenv(variable.constData()));
    }
    const auto restore = qScopeGuard([&] {
        for (int i = 0; i < variables.size(); ++i) {
            if (previous.at(i).isNull()) {
                qunsetenv(variables.at(i).constData());
            } else {
                qputenv(variables.at(i).constData(), previous.at(i));
            }
        }
    });
    auto resolve = [&](const QByteArray &pkexecUid, const QByteArray &sudoUid, const QByteArray &sudoUser) {
        const QList<QByteArray> values {pkexecUid, sudoUid, sudoUser};
        for (int i = 0; i < variables.size(); ++i) {
            if (values.at(i).isNull()) {
                qunsetenv(variables.at(i).constData());
            } else {
                qputenv(variables.at(i).constData(), values.at(i));
            }
        }
        return LauncherModel::invokingUser();
    };

    QCOMPARE(resolve(selfUid, {}, {}), selfName);
    QCOMPARE(resolve({}, selfUid, {}), selfName);
    QCOMPARE(resolve({}, {}, selfLogin), selfName);
    // A root lookup is skipped in favor of the next source, never returned.
    QCOMPARE(resolve("0", selfUid, {}), selfName);
    QCOMPARE(resolve("0", "0", selfLogin), selfName);
    QCOMPARE(resolve("0", {}, {}), QString());
    QCOMPARE(resolve("0", "0", "root"), QString());
    QCOMPARE(resolve({}, {}, "root"), QString());
    QCOMPARE(resolve({}, {}, {}), QString());
}

void TestLauncherModel::runsTerminalEntriesInAvailableTerminal_data()
{
    QTest::addColumn<QStringList>("installed");
    QTest::addColumn<QString>("terminalVariable");
    QTest::addColumn<QStringList>("expected");

    const QStringList command {"/bin/echo", "two words", "last"};
    QTest::newRow("debian-alternative-first")
        << QStringList {"x-terminal-emulator", "xfce4-terminal"} << QString()
        << QStringList {"x-terminal-emulator", "-e"} + command;
    QTest::newRow("xfce4-terminal-separate-arguments")
        << QStringList {"xfce4-terminal"} << QString() << QStringList {"xfce4-terminal", "-x"} + command;
    QTest::newRow("gnome-terminal-double-dash")
        << QStringList {"gnome-terminal"} << QString() << QStringList {"gnome-terminal", "--"} + command;
    QTest::newRow("kitty-direct") << QStringList {"kitty"} << QString() << QStringList {"kitty"} + command;
    QTest::newRow("terminal-variable-before-known")
        << QStringList {"konsole", "myterm"} << QString("myterm") << QStringList {"myterm", "-e"} + command;
    QTest::newRow("terminal-variable-known-form")
        << QStringList {"konsole", "xfce4-terminal"} << QString("xfce4-terminal")
        << QStringList {"xfce4-terminal", "-x"} + command;
    QTest::newRow("none-installed") << QStringList {} << QString() << QStringList {};
}

void TestLauncherModel::runsTerminalEntriesInAvailableTerminal()
{
    if (getuid() == 0) {
        QSKIP("a root toolbox ignores PATH and $TERMINAL when choosing a terminal");
    }
    QFETCH(QStringList, installed);
    QFETCH(QString, terminalVariable);
    QFETCH(QStringList, expected);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());

    // Each fake terminal records its own name and arguments, one per line.
    const QString bin = directory.filePath("bin");
    QVERIFY(QDir().mkpath(bin));
    for (const QString &terminal : std::as_const(installed)) {
        QVERIFY(writeFile(bin + '/' + terminal,
                          "#!/bin/sh\nprintf '%s\\n' \"${0##*/}\" \"$@\" > \"$HOME/terminal.txt\"\n"));
        QVERIFY(QFile::setPermissions(bin + '/' + terminal, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    const QByteArray previousPath = qgetenv("PATH");
    const QByteArray previousTerminal = qgetenv("TERMINAL");
    const auto restore = qScopeGuard([&] {
        qputenv("PATH", previousPath);
        if (previousTerminal.isNull()) {
            qunsetenv("TERMINAL");
        } else {
            qputenv("TERMINAL", previousTerminal);
        }
    });
    qputenv("PATH", bin.toUtf8());
    if (terminalVariable.isEmpty()) {
        qunsetenv("TERMINAL");
    } else {
        qputenv("TERMINAL", terminalVariable.toUtf8());
    }

    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    QVERIFY(writeFile(applications + "/console-tool.desktop",
                      "[Desktop Entry]\nType=Application\nName=Console Tool\nTerminal=true\n"
                      "Exec=/bin/echo \"two words\" last\n"));
    const QString listPath = directory.filePath("console.list");
    QVERIFY(writeFile(listPath, "Name=Console\nCategory=Utilities\nconsole-tool\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 1);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());

    if (expected.isEmpty()) {
        QCOMPARE(errors.count(), 1);
        QVERIFY(errors.constFirst().at(1).toString().contains(QStringLiteral("No terminal emulator found")));
        return;
    }
    QFile output(directory.filePath("terminal.txt"));
    QTRY_VERIFY(output.exists() && output.size() > 0);
    QVERIFY(output.open(QFile::ReadOnly));
    QCOMPARE(QString::fromUtf8(output.readAll()).split('\n', Qt::SkipEmptyParts), expected);
    QCOMPARE(errors.count(), 0);
}

void TestLauncherModel::runsRootTerminalsFromSystemDirectories()
{
    if (getuid() == 0) {
        QSKIP("needs an unprivileged user so root launches and protected edits go through pkexec");
    }
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());

    // The session offers its own terminals, through $TERMINAL and through PATH; neither may
    // host a root process. The fake pkexec only records what it was asked to run.
    const QString bin = directory.filePath("bin");
    QVERIFY(QDir().mkpath(bin));
    QVERIFY(writeFile(bin + "/pkexec", "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$HOME/pkexec.txt\"\n"));
    for (const char *name : {"/x-terminal-emulator", "/session-term"}) {
        QVERIFY(writeFile(bin + name, "#!/bin/sh\nexit 0\n"));
    }
    for (const char *name : {"/pkexec", "/x-terminal-emulator", "/session-term"}) {
        QVERIFY(QFile::setPermissions(bin + name, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    const QByteArray previousPath = qgetenv("PATH");
    const QByteArray previousTerminal = qgetenv("TERMINAL");
    const auto restore = qScopeGuard([&] {
        qputenv("PATH", previousPath);
        if (previousTerminal.isNull()) {
            qunsetenv("TERMINAL");
        } else {
            qputenv("TERMINAL", previousTerminal);
        }
    });
    qputenv("PATH", bin.toUtf8());
    qputenv("TERMINAL", (bin + "/session-term").toUtf8());

    // Whichever known terminal the system has, it must come from a system directory by
    // absolute path; with none installed, the launch is refused.
    const QStringList systemDirectories {"/usr/sbin", "/usr/bin", "/sbin", "/bin"};
    auto verifyRecordedTerminal = [&](const QStringList &tail, QSignalSpy &errors) {
        QFile record(directory.filePath("pkexec.txt"));
        if (!errors.isEmpty()) {
            QVERIFY(errors.constFirst().at(1).toString().contains(QStringLiteral("system directories")));
            QVERIFY(!record.exists());
            return;
        }
        QTRY_VERIFY(record.exists() && record.size() > 0);
        QVERIFY(record.open(QFile::ReadOnly));
        const QStringList arguments = QString::fromUtf8(record.readAll()).split('\n', Qt::SkipEmptyParts);
        record.close();
        QVERIFY(record.remove());
        // pkexec runs env, whose NAME=value and --chdir= arguments precede the terminal.
        QVERIFY(!arguments.isEmpty() && arguments.constFirst() == QLatin1String("env"));
        const auto terminal = std::find_if(arguments.cbegin() + 1, arguments.cend(),
                                           [](const QString &argument) { return !argument.contains('='); });
        QVERIFY(terminal != arguments.cend());
        QVERIFY2(QFileInfo(*terminal).isAbsolute() && systemDirectories.contains(QFileInfo(*terminal).path()),
                 qPrintable(*terminal));
        QCOMPARE(arguments.mid(arguments.size() - tail.size()), tail);
    };

    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    QVERIFY(writeFile(applications + "/root-console.desktop",
                      "[Desktop Entry]\nType=Application\nName=Root Console\nTerminal=true\n"
                      "Exec=/bin/echo \"two words\"\n"));
    const QString listPath = directory.filePath("protected.list");
    QVERIFY(writeFile(listPath, "Name=Protected\nCategory=Utilities\nroot-console root\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 1);

    QSignalSpy launchErrors(&model, &LauncherModel::errorOccurred);
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
    verifyRecordedTerminal({"/bin/echo", "two words"}, launchErrors);
    if (QTest::currentTestFailed()) {
        return;
    }

    // A list the user can't write is edited through pkexec; with xdg-mime unavailable the
    // default editor is nano, which needs a terminal that then runs as root as well.
    QVERIFY(QFile::setPermissions(listPath, QFile::ReadOwner));
    QSignalSpy editErrors(&model, &LauncherModel::errorOccurred);
    model.edit();
    verifyRecordedTerminal({"nano", listPath}, editErrors);
}

void TestLauncherModel::tracksLaunchersPerWorkingDirectory()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    for (const char *name : {"first", "second"}) {
        const QString workDir = directory.filePath(name);
        QVERIFY(QDir().mkpath(workDir));
        QVERIFY(writeFile(applications + "/sleep-" + name + ".desktop",
                          "[Desktop Entry]\nType=Application\nName=Sleep " + QByteArray(name)
                              + "\nExec=/bin/sleep 0.5\nPath=" + workDir.toUtf8() + "\n"));
    }
    const QString listPath = directory.filePath("sleep.list");
    QVERIFY(writeFile(listPath, "Name=Sleep\nCategory=Utilities\nsleep-first\nsleep-second\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 2);
    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
    model.launch(model.data(model.index(1), LauncherModel::SourceIndexRole).toInt());
    QCOMPARE(errors.count(), 0);
    model.launch(model.data(model.index(1), LauncherModel::SourceIndexRole).toInt());
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.constFirst().at(0).toString(), QStringLiteral("Launcher already running"));
}

void TestLauncherModel::leavesTrackedLaunchersRunningOnExit()
{
    if (getuid() == 0) {
        QSKIP("root launchers are only tracked through pkexec for unprivileged users");
    }
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());

    // A pass-through pkexec makes the root launcher a tracked child of the model.
    const QString bin = directory.filePath("bin");
    QVERIFY(QDir().mkpath(bin));
    QVERIFY(writeFile(bin + "/pkexec", "#!/bin/sh\nexec \"$@\"\n"));
    const QString program = directory.filePath("long-running");
    QVERIFY(writeFile(program, "#!/bin/sh\necho $$ > \"$HOME/pid.txt\"\nexec sleep 30\n"));
    for (const QString &tool : {bin + "/pkexec", program}) {
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    const QByteArray previousPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", previousPath); });
    qputenv("PATH", bin.toUtf8() + ':' + previousPath);

    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    QVERIFY(writeFile(applications + "/long-running.desktop",
                      "[Desktop Entry]\nType=Application\nName=Long Running\nExec=" + program.toUtf8() + "\n"));
    const QString listPath = directory.filePath("long.list");
    QVERIFY(writeFile(listPath, "Name=Long\nCategory=Utilities\nlong-running root\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    QElapsedTimer timer;
    {
        LauncherModel model(parser, listPath, icons);
        QCOMPARE(model.rowCount(), 1);
        model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
        QFile pidFile(directory.filePath("pid.txt"));
        QTRY_VERIFY(pidFile.exists() && pidFile.size() > 0);
        timer.start();
    }
    QVERIFY2(timer.elapsed() < 5000, "destroying the model waited for the launched application");

    QFile pidFile(directory.filePath("pid.txt"));
    QVERIFY(pidFile.open(QFile::ReadOnly));
    const pid_t pid = QString::fromUtf8(pidFile.readAll()).trimmed().toInt();
    QVERIFY(pid > 0);
    const auto stopChild = qScopeGuard([pid] { ::kill(pid, SIGTERM); });
    QCOMPARE(::kill(pid, 0), 0);
}

void TestLauncherModel::releasesTrackedLauncherThatFailsToStartOnExit()
{
    if (getuid() == 0) {
        QSKIP("root launchers are only tracked through pkexec for unprivileged users");
    }
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());

    // With no pkexec on PATH, the tracked launch is still starting when the model goes away
    // and then fails to start; the released process must still delete itself.
    const QString bin = directory.filePath("bin");
    QVERIFY(QDir().mkpath(bin));
    const QByteArray previousPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", previousPath); });
    qputenv("PATH", bin.toUtf8());

    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    QVERIFY(writeFile(applications + "/true-app.desktop",
                      "[Desktop Entry]\nType=Application\nName=True App\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("true.list");
    QVERIFY(writeFile(listPath, "Name=True\nCategory=Utilities\ntrue-app root\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    QPointer<QProcess> process;
    {
        LauncherModel model(parser, listPath, icons);
        QCOMPARE(model.rowCount(), 1);
        model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
        const auto processes = model.findChildren<QProcess *>(Qt::FindDirectChildrenOnly);
        QCOMPARE(processes.size(), 1);
        process = processes.constFirst();
        QVERIFY(process->state() != QProcess::NotRunning);
    }
    QVERIFY(process);
    QTRY_VERIFY(process.isNull());
}

void TestLauncherModel::leavesTargetAutostartWhenOpeningSymlink()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
    const auto restoreConfig = qScopeGuard([&] {
        if (previousConfig.isNull()) {
            qunsetenv("XDG_CONFIG_HOME");
        } else {
            qputenv("XDG_CONFIG_HOME", previousConfig);
        }
    });
    qputenv("HOME", directory.path().toUtf8());
    qunsetenv("XDG_CONFIG_HOME");
    const QString real = directory.filePath("real.list");
    const QString link = directory.filePath("link.list");
    QVERIFY(writeFile(real, "Name=Real\nCategory=Utilities\n/bin/true\n"));
    QVERIFY(QFile::link(real, link));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider realIcons;
    LauncherModel realModel(parser, real, realIcons);
    realModel.setStartupEnabled(true);
    QVERIFY(realModel.startupEnabled());
    const QDir autostart(directory.filePath(".config/autostart"));
    const QStringList realEntries = autostart.entryList({"*.desktop"}, QDir::Files);
    QCOMPARE(realEntries.size(), 1);

    LauncherIconProvider linkIcons;
    LauncherModel linkModel(parser, link, linkIcons);
    QVERIFY(!linkModel.startupEnabled());
    QCOMPARE(autostart.entryList({"*.desktop"}, QDir::Files), realEntries);

    LauncherIconProvider reopenedIcons;
    LauncherModel reopened(parser, real, reopenedIcons);
    QVERIFY(reopened.startupEnabled());
}

void TestLauncherModel::leavesTargetLegacyAutostartWhenOpeningSymlink()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
    const auto restoreConfig = qScopeGuard([&] {
        if (previousConfig.isNull()) {
            qunsetenv("XDG_CONFIG_HOME");
        } else {
            qputenv("XDG_CONFIG_HOME", previousConfig);
        }
    });
    qputenv("HOME", directory.path().toUtf8());
    qunsetenv("XDG_CONFIG_HOME");
    // A symlink with the target's name, in another directory, so both share the legacy
    // autostart file name tools.desktop.
    QVERIFY(QDir().mkpath(directory.filePath("lists")));
    QVERIFY(QDir().mkpath(directory.filePath("links")));
    const QString real = directory.filePath("lists/tools.list");
    const QString link = directory.filePath("links/tools.list");
    QVERIFY(writeFile(real, "Name=Tools\nCategory=Utilities\n/bin/true\n"));
    QVERIFY(QFile::link(real, link));
    const QDir autostart(directory.filePath(".config/autostart"));
    QVERIFY(QDir().mkpath(autostart.path()));
    const QString legacy = autostart.filePath("tools.desktop");
    QVERIFY(writeFile(legacy, "[Desktop Entry]\nType=Application\nName=Tools\nExec=custom-toolbox " + real.toUtf8() + "\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    {
        LauncherIconProvider linkIcons;
        LauncherModel linkModel(parser, link, linkIcons);
        QVERIFY(!linkModel.startupEnabled());
        QCOMPARE(autostart.entryList({"*.desktop"}, QDir::Files), QStringList {"tools.desktop"});
    }

    // Opening the list the entry names still migrates it.
    LauncherIconProvider realIcons;
    LauncherModel realModel(parser, real, realIcons);
    QVERIFY(realModel.startupEnabled());
    QVERIFY(!QFile::exists(legacy));
    QCOMPARE(autostart.entryList({"*.desktop"}, QDir::Files).size(), 1);
}

void TestLauncherModel::keepsAutostartAcrossSymlinkRetarget()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
    const auto restoreConfig = qScopeGuard([&] {
        if (previousConfig.isNull()) {
            qunsetenv("XDG_CONFIG_HOME");
        } else {
            qputenv("XDG_CONFIG_HOME", previousConfig);
        }
    });
    qputenv("HOME", directory.path().toUtf8());
    qunsetenv("XDG_CONFIG_HOME");
    const QString one = directory.filePath("one.list");
    const QString two = directory.filePath("two.list");
    const QString link = directory.filePath("link.list");
    QVERIFY(writeFile(one, "Name=One\nCategory=Utilities\n/bin/true\n"));
    QVERIFY(writeFile(two, "Name=Two\nCategory=Utilities\n/bin/true\n"));
    QVERIFY(QFile::link(one, link));

    // An entry written by an earlier release, keyed by the symlink target, is migrated.
    const QDir autostart(directory.filePath(".config/autostart"));
    QVERIFY(QDir().mkpath(autostart.path()));
    const QString canonicalHash = sourceHash(QFileInfo(one).canonicalFilePath());
    const QString oldEntry = autostart.filePath("custom-toolbox-" + canonicalHash.left(16) + ".desktop");
    QVERIFY(writeFile(oldEntry, "[Desktop Entry]\nExec=custom-toolbox " + link.toUtf8()
                                    + "\nX-Custom-Toolbox-Managed=true\nX-Custom-Toolbox-Source-SHA256="
                                    + canonicalHash.toUtf8() + "\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, link, icons);
    QVERIFY(model.startupEnabled());
    QVERIFY(!QFile::exists(oldEntry));
    QCOMPARE(autostart.entryList({"*.desktop"}, QDir::Files),
             QStringList {"custom-toolbox-" + sourceHash(link).left(16) + ".desktop"});

    QVERIFY(QFile::remove(link));
    QVERIFY(QFile::link(two, link));
    LauncherIconProvider reopenedIcons;
    LauncherModel reopened(parser, link, reopenedIcons);
    QVERIFY(reopened.startupEnabled());

    QSignalSpy errors(&model, &LauncherModel::errorOccurred);
    model.setStartupEnabled(false);
    QCOMPARE(errors.count(), 0);
    QVERIFY(!model.startupEnabled());
    QVERIFY(autostart.entryList({"*.desktop"}, QDir::Files).isEmpty());
}

void TestLauncherModel::decodesDesktopEntryStrings()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    const QString probe = directory.filePath("name probe tool");
    QVERIFY(writeFile(probe, "#!/bin/sh\nprintf '%s' \"$1\" > \"$HOME/name.txt\"\n"));
    QVERIFY(QFile::setPermissions(probe, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    QVERIFY(writeFile(applications + "/suite.desktop",
                      "[Desktop Entry]\nType=Application\nName=MX Tools\\sSuite\nComment=First\\sline\nExec=\""
                          + probe.toUtf8() + "\" %c\nTryExec=" + directory.path().toUtf8()
                          + "/name\\sprobe tool\n"));
    // A translation that starts with an escaped space still loses the MX prefix.
    QVERIFY(writeFile(applications + "/leading.desktop",
                      "[Desktop Entry]\nType=Application\nName=\\sMX Leading\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("decode.list");
    QVERIFY(writeFile(listPath, "Name=Decode\nCategory=Utilities\nsuite\nleading\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Tools Suite"));
    QCOMPARE(model.data(model.index(0), LauncherModel::CommentRole).toString(), QStringLiteral("First line"));
    QCOMPARE(model.data(model.index(1), LauncherModel::NameRole).toString(), QStringLiteral("Leading"));

    // %c gets the full decoded Name, including the prefix the label drops.
    model.launch(model.data(model.index(0), LauncherModel::SourceIndexRole).toInt());
    QFile output(directory.filePath("name.txt"));
    QTRY_VERIFY(output.exists() && output.size() > 0);
    QVERIFY(output.open(QFile::ReadOnly));
    QCOMPARE(QString::fromUtf8(output.readAll()), QStringLiteral("MX Tools Suite"));
}

void TestLauncherModel::resolvesLiteralDesktopName_data()
{
    QTest::addColumn<bool>("withOther");
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QByteArray>("entry");
    QTest::newRow("literal alone") << false << QStringLiteral("tool[1].desktop") << QByteArray("tool[1].desktop");
    QTest::newRow("with wildcard match") << true << QStringLiteral("tool[1].desktop") << QByteArray("tool[1].desktop");
    QTest::newRow("case-insensitive name") << false << QStringLiteral("org.example.Tool.desktop") << QByteArray("org.example.tool");
}

void TestLauncherModel::resolvesLiteralDesktopName()
{
    QFETCH(bool, withOther);
    QFETCH(QString, fileName);
    QFETCH(QByteArray, entry);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    if (withOther) {
        QVERIFY(writeFile(applications + "/tool1.desktop",
                          "[Desktop Entry]\nType=Application\nName=Other\nExec=/bin/false\n"));
    }
    QVERIFY(writeFile(QDir(applications).filePath(fileName),
                      "[Desktop Entry]\nType=Application\nName=Literal\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("literal.list");
    QVERIFY(writeFile(listPath, "Category=Utilities\n" + entry + "\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Literal"));
}

void TestLauncherModel::triesDistinctDesktopIdsForExecutable_data()
{
    QTest::addColumn<QByteArray>("overrideContents");
    QTest::addColumn<bool>("withOther");
    QTest::newRow("hidden candidate") << QByteArray("Type=Application\nName=Hidden\nExec=/bin/true\nHidden=true\n") << true;
    QTest::newRow("minimal hidden override") << QByteArray("Hidden=true\n") << false;
    QTest::newRow("override changed command") << QByteArray("Type=Application\nName=New command\nExec=/bin/false\n") << true;
}

void TestLauncherModel::triesDistinctDesktopIdsForExecutable()
{
    QFETCH(QByteArray, overrideContents);
    QFETCH(bool, withOther);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QByteArray previousDirs = qgetenv("XDG_DATA_DIRS");
    const auto restoreDirs = qScopeGuard([&] {
        if (previousDirs.isNull()) {
            qunsetenv("XDG_DATA_DIRS");
        } else {
            qputenv("XDG_DATA_DIRS", previousDirs);
        }
    });
    qputenv("XDG_DATA_DIRS", directory.filePath("system").toUtf8());
    const QString vendor = directory.filePath("share/applications/vendor");
    const QString system = directory.filePath("system/applications");
    QVERIFY(QDir().mkpath(vendor));
    QVERIFY(QDir().mkpath(system));
    const QByteArray alpha = "[Desktop Entry]\nType=Application\nName=Alpha\nExec=/bin/true\n";
    const QString overridePath = vendor + "/alpha.desktop";
    QVERIFY(writeFile(overridePath, "[Desktop Entry]\n" + overrideContents));
    // vendor/alpha.desktop and vendor-alpha.desktop have the same XDG desktop ID.
    QVERIFY(writeFile(system + "/vendor-alpha.desktop", alpha));
    // This file sorts before zeta and only matches the requested executable by its suffix.
    QVERIFY(writeFile(system + "/org.example.true.desktop",
                      "[Desktop Entry]\nType=Application\nName=Unrelated\nExec=/bin/false\n"));
    if (withOther) {
        QVERIFY(writeFile(system + "/zeta.desktop", "[Desktop Entry]\nType=Application\nName=Zeta\nExec=/bin/true\n"));
    }
    const QString listPath = directory.filePath("candidates.list");
    QVERIFY(writeFile(listPath, "Category=Utilities\ntrue\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), withOther ? 1 : 0);
    if (withOther) {
        QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Zeta"));
    }

    QVERIFY(writeFile(overridePath, alpha));
    QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Alpha"));
}

void TestLauncherModel::distinguishesShortDesktopNamesFromExecutables()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString applications = directory.filePath("share/applications");
    QVERIFY(QDir().mkpath(applications));
    const QString binary = directory.filePath("toolbox-test-program");
    QVERIFY(writeFile(binary, "#!/bin/sh\nexit 0\n"));
    QVERIFY(QFile::setPermissions(binary, QFile::ReadOwner | QFile::ExeOwner));
    const QByteArray previousPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", previousPath); });
    qputenv("PATH", directory.path().toUtf8() + ':' + previousPath);
    const QByteArray desktop = "[Desktop Entry]\nType=Application\nName=Desktop alias\nExec=/bin/false\n";
    QVERIFY(writeFile(applications + "/org.example.toolbox-test-program.desktop", desktop));
    QVERIFY(writeFile(applications + "/org.example.toolbox-test-shortname.desktop", desktop));
    const QString listPath = directory.filePath("names.list");
    QVERIFY(writeFile(listPath, "Category=Tools\ntoolbox-test-program\ntoolbox-test-shortname\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("toolbox-test-program"));
    QCOMPARE(model.data(model.index(1), LauncherModel::NameRole).toString(), QStringLiteral("Desktop alias"));
}

void TestLauncherModel::appliesDesktopIdOverrideToFilename_data()
{
    QTest::addColumn<QString>("userRelative");
    QTest::addColumn<QString>("systemRelative");
    const QString flat = QStringLiteral("vendor-toolbox-override.desktop");
    const QString nested = QStringLiteral("vendor/toolbox-override.desktop");
    QTest::newRow("nested user copy") << nested << flat;
    QTest::newRow("flat user copy") << flat << nested;
}

void TestLauncherModel::appliesDesktopIdOverrideToFilename()
{
    QFETCH(QString, userRelative);
    QFETCH(QString, systemRelative);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QByteArray previousDirs = qgetenv("XDG_DATA_DIRS");
    const auto restoreDirs = qScopeGuard([&] {
        if (previousDirs.isNull()) {
            qunsetenv("XDG_DATA_DIRS");
        } else {
            qputenv("XDG_DATA_DIRS", previousDirs);
        }
    });
    qputenv("XDG_DATA_DIRS", directory.filePath("system").toUtf8());
    const QString userFile = directory.filePath("share/applications/" + userRelative);
    const QString systemFile = directory.filePath("system/applications/" + systemRelative);
    QVERIFY(QDir().mkpath(QFileInfo(userFile).absolutePath()));
    QVERIFY(QDir().mkpath(QFileInfo(systemFile).absolutePath()));
    const QByteArray hidden = "[Desktop Entry]\nHidden=true\n";
    QVERIFY(writeFile(userFile, hidden));
    QVERIFY(writeFile(systemFile, "[Desktop Entry]\nType=Application\nName=System\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("explicit.list");
    QVERIFY(writeFile(listPath, "Category=Tools\n" + QFileInfo(systemFile).fileName().toUtf8()
                                    + "\n/bin/false alias Survivor\n"));
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    const auto firstName = [&] { return model.data(model.index(0), LauncherModel::NameRole).toString(); };
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(firstName(), QStringLiteral("Survivor"));
    QVERIFY(writeFile(userFile, "[Desktop Entry]\nType=Application\nName=User\nExec=/bin/true\n"));
    QTRY_COMPARE(firstName(), QStringLiteral("User"));
    QVERIFY(QFile::remove(userFile));
    QTRY_COMPARE(firstName(), QStringLiteral("System"));
    QVERIFY(writeFile(userFile, hidden));
    QTRY_COMPARE(model.rowCount(), 1);
    QCOMPARE(firstName(), QStringLiteral("Survivor"));
}

void TestLauncherModel::reloadsEditedDesktopFile()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString vendor = directory.filePath("share/applications/vendor");
    QVERIFY(QDir().mkpath(vendor));
    const QString desktopPath = vendor + "/watched-tool.desktop";
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Original Tool\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("watch.list");
    QVERIFY(writeFile(listPath, "Name=Watch\nCategory=Utilities\nwatched-tool\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Original Tool"));

    // Truncate and rewrite in place (same inode), which no directory watch reports.
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Edited Tool\nExec=/bin/true\n"));
    QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Edited Tool"));

    // Replace the file (new inode); the restored watch must still see later in-place edits.
    QVERIFY(writeFile(desktopPath + ".new", "[Desktop Entry]\nType=Application\nName=Replaced Tool\nExec=/bin/true\n"));
    QVERIFY(QFile::remove(desktopPath));
    QVERIFY(QFile::rename(desktopPath + ".new", desktopPath));
    QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Replaced Tool"));
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Final Tool\nExec=/bin/true\n"));
    QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Final Tool"));
}

void TestLauncherModel::reloadsWhenOnlyEntryIsUnhidden()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString vendor = directory.filePath("share/applications/vendor");
    QVERIFY(QDir().mkpath(vendor));
    const QString desktopPath = vendor + "/hidden-tool.desktop";
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Hidden Tool\nExec=/bin/true\nHidden=true\n"));
    const QString listPath = directory.filePath("hidden.list");
    QVERIFY(writeFile(listPath, "Name=Hidden\nCategory=Utilities\nhidden-tool\n"));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.rowCount(), 0);

    // Un-hide in place (same inode), which only a watch on the file itself reports.
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Hidden Tool\nExec=/bin/true\n"));
    QTRY_COMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Hidden Tool"));
}

void TestLauncherModel::reloadsWhenRemovedDesktopFileReturns_data()
{
    QTest::addColumn<bool>("withSurvivor");
    QTest::newRow("only entry") << false;
    QTest::newRow("with surviving entry") << true;
}

void TestLauncherModel::reloadsWhenRemovedDesktopFileReturns()
{
    QFETCH(bool, withSurvivor);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString vendor = directory.filePath("share/applications/vendor");
    QVERIFY(QDir().mkpath(vendor));
    const QString desktopPath = vendor + "/returning-tool.desktop";
    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Original Tool\nExec=/bin/true\n"));
    const QString listPath = directory.filePath("returning.list");
    QByteArray list = "Name=Returning\nCategory=Utilities\nreturning-tool\n";
    if (withSurvivor) {
        list += "/bin/true\n";
    }
    QVERIFY(writeFile(listPath, list));

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Original Tool"));

    // Wait for the deletion to be processed before restoring the desktop file.
    QVERIFY(QFile::remove(desktopPath));
    if (withSurvivor) {
        QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("true"));
        QCOMPARE(model.rowCount(), 1);
        QVERIFY(model.reloadMessage().isEmpty());
    } else {
        QTRY_VERIFY(!model.reloadMessage().isEmpty());
        QCOMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Original Tool"));
    }

    QVERIFY(writeFile(desktopPath, "[Desktop Entry]\nType=Application\nName=Returned Tool\nExec=/bin/true\n"));
    QTRY_COMPARE(model.data(model.index(0), LauncherModel::NameRole).toString(), QStringLiteral("Returned Tool"));
    QCOMPARE(model.rowCount(), withSurvivor ? 2 : 1);
    QVERIFY(model.reloadMessage().isEmpty());
}

void TestLauncherModel::restoresPreferredDesktopAfterFallback()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("share").toUtf8());
    const QString applications = directory.filePath("share/applications");
    const QString executable = directory.filePath("toolbox-fallback-test");
    QVERIFY(QFile::link(QStringLiteral("/bin/true"), executable));
    const QString preferred = applications + "/a/first.desktop";
    const QString alternate = applications + "/b/second.desktop";
    const QString last = applications + "/c/third.desktop";
    const auto writeDesktop = [&](const QString &path, const QByteArray &name) {
        return QDir().mkpath(QFileInfo(path).absolutePath())
               && writeFile(path, "[Desktop Entry]\nType=Application\nName=" + name
                                      + "\nExec=\"" + executable.toUtf8() + "\"\n");
    };
    QVERIFY(writeDesktop(preferred, "Preferred"));
    QVERIFY(writeDesktop(alternate, "Alternate"));
    QVERIFY(writeDesktop(last, "Last"));
    const QString listPath = directory.filePath("fallback.list");
    QVERIFY(writeFile(listPath, "Category=Tools\ntoolbox-fallback-test\n"));
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("remove-checkbox"), QStringLiteral("test option")});
    QVERIFY(parser.parse({QStringLiteral("custom-toolbox")}));
    LauncherIconProvider icons;
    LauncherModel model(parser, listPath, icons);
    const auto name = [&] { return model.data(model.index(0), LauncherModel::NameRole).toString(); };
    QCOMPARE(name(), QStringLiteral("Preferred"));
    QVERIFY(QFile::remove(preferred));
    QTRY_COMPARE(name(), QStringLiteral("Alternate"));
    QVERIFY(QFile::remove(alternate));
    QTRY_COMPARE(name(), QStringLiteral("Last"));
    QVERIFY(writeDesktop(alternate, "Restored alternate"));
    QTRY_COMPARE(name(), QStringLiteral("Restored alternate"));
    QVERIFY(writeDesktop(preferred, "Restored preferred"));
    QTRY_COMPARE(name(), QStringLiteral("Restored preferred"));
}

QTEST_MAIN(TestLauncherModel)
#include "test_launchermodel.moc"
