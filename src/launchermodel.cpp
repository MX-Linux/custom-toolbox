/**********************************************************************
 * Copyright (C) 2017-2026 MX Authors
 *
 * This file is part of custom-toolbox.
 **********************************************************************/

#include "launchermodel.h"

#include "common.h"
#include "iconloader.h"
#include "launcherparser.h"

#include <algorithm>
#include <pwd.h>
#include <utility>
#include <unistd.h>

#include <QApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStringView>
#include <QTextStream>
#include <QUrl>

namespace
{
QString commandDescription(const QString &program, const QStringList &arguments)
{
    QStringList parts {program};
    parts.append(arguments);
    return parts.join(QLatin1Char(' '));
}

bool isPkexecProgram(const QString &program)
{
    return QFileInfo(program).fileName() == QLatin1String("pkexec");
}

bool isProcessRunning(qint64 pid)
{
    QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!statFile.open(QFile::ReadOnly | QFile::Text)) {
        return false;
    }
    const QString stat = QString::fromLocal8Bit(statFile.readAll());
    const int closingParen = stat.lastIndexOf(QLatin1Char(')'));
    if (closingParen < 0 || closingParen + 2 >= stat.size()) {
        return false;
    }
    const QChar state = stat.at(closingParen + 2);
    return state != QLatin1Char('Z') && state != QLatin1Char('X');
}

QString homeDirectoryForUser(const QString &user)
{
    if (const passwd *entry = getpwnam(user.toLocal8Bit().constData())) {
        return QString::fromLocal8Bit(entry->pw_dir);
    }
    return {};
}

// Find a terminal emulator and build the arguments that make it run `command`, keeping the
// command's arguments separate. A terminal that runs as root is chosen only among known
// emulators in the system directories pkexec searches, and returned as an absolute path, so
// neither $TERMINAL nor the user's PATH selects a privileged program. Otherwise the Debian
// alternative comes first, then $TERMINAL, then common emulators, and a name found on PATH
// is returned as a name.
bool terminalCommand(const QStringList &command, bool asRoot, QString *program, QStringList *arguments,
                     QString *errorMessage)
{
    // The option that introduces the command and its separate arguments; empty when the
    // command follows directly. (xfce4-terminal's and mate-terminal's -e take one string.)
    static const QList<std::pair<QString, QString>> knownTerminals {
        {QStringLiteral("x-terminal-emulator"), QStringLiteral("-e")},
        {QStringLiteral("xdg-terminal-exec"), QString()},
        {QStringLiteral("konsole"), QStringLiteral("-e")},
        {QStringLiteral("gnome-terminal"), QStringLiteral("--")},
        {QStringLiteral("xfce4-terminal"), QStringLiteral("-x")},
        {QStringLiteral("mate-terminal"), QStringLiteral("-x")},
        {QStringLiteral("terminator"), QStringLiteral("-x")},
        {QStringLiteral("alacritty"), QStringLiteral("-e")},
        {QStringLiteral("kitty"), QString()},
        {QStringLiteral("foot"), QString()},
        {QStringLiteral("xterm"), QStringLiteral("-e")},
    };
    static const QStringList systemDirectories {QStringLiteral("/usr/sbin"), QStringLiteral("/usr/bin"),
                                                QStringLiteral("/sbin"), QStringLiteral("/bin")};
    QStringList candidates;
    for (const auto &terminal : knownTerminals) {
        candidates << terminal.first;
    }
    if (!asRoot) {
        if (const QString preferred = qEnvironmentVariable("TERMINAL").trimmed(); !preferred.isEmpty()) {
            candidates.insert(1, preferred);
        }
    }
    for (const QString &candidate : std::as_const(candidates)) {
        const QString found = asRoot ? QStandardPaths::findExecutable(candidate, systemDirectories)
                                     : QStandardPaths::findExecutable(candidate);
        if (found.isEmpty()) {
            continue;
        }
        const QString name = QFileInfo(candidate).fileName();
        QString option = QStringLiteral("-e");
        for (const auto &terminal : knownTerminals) {
            if (terminal.first == name) {
                option = terminal.second;
                break;
            }
        }
        *program = asRoot ? found : candidate;
        *arguments = option.isEmpty() ? command : QStringList {option} + command;
        return true;
    }
    *errorMessage = asRoot
                        ? QCoreApplication::translate("MainWindow", "No terminal emulator is installed in the system directories, so this cannot run as administrator in a terminal.")
                        : QCoreApplication::translate("MainWindow", "No terminal emulator found. Install one or set the TERMINAL environment variable.");
    return false;
}

QString desktopEntryValue(const QString &text, const QString &key, const QString &lang)
{
    const QString exactKey = key + QLatin1Char('[') + lang + QLatin1String("]=");
    const QString shortKey = key + QLatin1Char('[') + lang.section('_', 0, 0) + QLatin1String("]=");
    const QString fallbackKey = key + QLatin1Char('=');
    QString exactValue;
    QString shortValue;
    QString fallbackValue;
    bool inDesktopEntry {};

    const QStringView textView(text);
    qsizetype pos = 0;
    while (pos < textView.size()) {
        qsizetype endPos = textView.indexOf(QLatin1Char('\n'), pos);
        if (endPos < 0) {
            endPos = textView.size();
        }
        const QStringView line = textView.mid(pos, endPos - pos).trimmed();
        pos = endPos + 1;

        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            inDesktopEntry = line == QLatin1String("[Desktop Entry]");
            continue;
        }
        if (!inDesktopEntry) {
            continue;
        }
        if (line.startsWith(exactKey)) {
            exactValue = line.mid(exactKey.size()).toString();
        } else if (line.startsWith(shortKey)) {
            shortValue = line.mid(shortKey.size()).toString();
        } else if (line.startsWith(fallbackKey)) {
            fallbackValue = line.mid(fallbackKey.size()).toString();
        }
    }
    return !exactValue.isEmpty() ? exactValue : (!shortValue.isEmpty() ? shortValue : fallbackValue);
}
}

LauncherIconProvider::LauncherIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Pixmap)
{
}

void LauncherIconProvider::clear()
{
    icons.clear();
}

void LauncherIconProvider::insert(const QString &key, const QIcon &icon)
{
    icons.insert(key, icon);
}

QPixmap LauncherIconProvider::requestPixmap(const QString &id, QSize *size, const QSize &requestedSize)
{
    const QSize target = requestedSize.isValid() ? requestedSize : QSize(48, 48);
    const QPixmap pixmap = icons.value(id.section(QLatin1Char('?'), 0, 0)).pixmap(target);
    if (size != nullptr) {
        *size = pixmap.size();
    }
    return pixmap;
}

LauncherModel::LauncherModel(const QCommandLineParser &argParser, const QString &listFile,
                             LauncherIconProvider &provider, QObject *parent,
                             const std::optional<AppImage> &appImage)
    : QAbstractListModel(parent),
      iconProvider(provider),
      fileLocation(Config::ConfigDir),
      fileName(QFileInfo(listFile).absoluteFilePath()),
      removeStartupCheckbox(argParser.isSet(QStringLiteral("remove-checkbox")))
{
    QSettings settings(Config::ConfigFile, QSettings::NativeFormat);
    auto integerSetting = [&settings](const QString &key, int fallback, int minimum) {
        bool ok = false;
        const int value = settings.value(key, fallback).toInt(&ok);
        return ok ? std::max(minimum, value) : fallback;
    };
    configuredMinimumWidth = integerSetting(QStringLiteral("min_width"), 720, 300);
    configuredMinimumHeight = integerSetting(QStringLiteral("min_height"), 560, 300);
    configuredIconSize = integerSetting(QStringLiteral("icon_size"), 0, 0);
    configuredColumns = integerSetting(QStringLiteral("fixed_number_columns"), 0, 0);
    hideGui = settings.value(QStringLiteral("hideGUI"), false).toBool();
    guiEditor = settings.value(QStringLiteral("gui_editor")).toString();

    fileReloadTimer.setSingleShot(true);
    fileReloadTimer.setInterval(200);
    connect(&fileReloadTimer, &QTimer::timeout, this, &LauncherModel::refreshIfFileChanged);
    connect(&fileWatcher, &QFileSystemWatcher::fileChanged, this, &LauncherModel::handleFileChanged);
    connect(&fileWatcher, &QFileSystemWatcher::directoryChanged, this, &LauncherModel::handleDirectoryChanged);

    if (appImage && !prepareAppImageStartup(*appImage)) {
        startupProgram.clear();
    }
    readFile(fileName);
    if (!startupProgram.isEmpty()) {
        migrateLegacyAutostart();
        startupState = isManagedAutostartFile(autostartFilePath());
        if (appImage && startupState) {
            // Repair a moved AppImage without taking over a working native installation.
            QString program;
            QString error;
            if (autostartRunsThisList(autostartFilePath(), &program) && program != startupProgram
                && QStandardPaths::findExecutable(program).isEmpty() && !writeAutostartFile(&error)) {
                qWarning() << error;
            }
        }
    }
    watchFile(fileName);
    watchDesktopApplicationDirectories();
}

int LauncherModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(visibleRows.size());
}

QVariant LauncherModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= visibleRows.size()) {
        return {};
    }
    const int sourceIndex = visibleRows.at(index.row());
    const ItemInfo &item = allItems.at(sourceIndex);
    switch (role) {
    case NameRole:
        return item.name;
    case CommentRole:
        return item.comment;
    case CategoryRole:
        return item.category;
    case IconSourceRole:
        return QStringLiteral("image://launchericons/") + QString::number(sourceIndex)
               + QStringLiteral("?revision=") + QString::number(iconRevision);
    case SourceIndexRole:
        return sourceIndex;
    default:
        return {};
    }
}

QHash<int, QByteArray> LauncherModel::roleNames() const
{
    static const QHash<int, QByteArray> roles {{NameRole, "name"},
                                               {CommentRole, "comment"},
                                               {CategoryRole, "category"},
                                               {IconSourceRole, "iconSource"},
                                               {SourceIndexRole, "sourceIndex"}};
    return roles;
}

QString LauncherModel::search() const
{
    return searchText;
}

void LauncherModel::setSearch(const QString &value)
{
    const QString query = value.trimmed();
    if (searchText == query) {
        return;
    }
    searchText = query;
    emit searchChanged();
    refilter();
}

int LauncherModel::selectedCategoryIndex() const
{
    return selectedIndex;
}

void LauncherModel::setSelectedCategoryIndex(int index)
{
    if (index == selectedIndex || index < 0 || index >= categoryNames.size()) {
        return;
    }
    selectedIndex = index;
    emit selectedCategoryIndexChanged();
    refilter();
}

QStringList LauncherModel::categories() const
{
    return categoryNames;
}

QString LauncherModel::title() const
{
    return launcherTitle;
}

QString LauncherModel::description() const
{
    return launcherDescription;
}

QString LauncherModel::customName() const
{
    return launcherCustomName;
}

bool LauncherModel::startupEnabled() const
{
    return startupState;
}

bool LauncherModel::startupVisible() const
{
    return !removeStartupCheckbox && !startupProgram.isEmpty();
}

QString LauncherModel::reloadMessage() const
{
    return reloadStatusMessage;
}

void LauncherModel::refilter()
{
    beginResetModel();
    visibleRows.clear();
    const QString category = categoryNames.value(selectedIndex);
    const bool hasSearch = !searchText.isEmpty();
    for (int i = 0; i < allItems.size(); ++i) {
        const ItemInfo &item = allItems.at(i);
        const bool categoryMatches = hasSearch || selectedIndex == 0 || item.category == category;
        const bool textMatches = !hasSearch || item.name.contains(searchText, Qt::CaseInsensitive)
                                 || item.comment.contains(searchText, Qt::CaseInsensitive)
                                 || item.category.contains(searchText, Qt::CaseInsensitive);
        if (categoryMatches && textMatches) {
            visibleRows.append(i);
        }
    }
    endResetModel();
}

LauncherModel::DesktopFileMatches LauncherModel::desktopFileCandidates(const QString &appName) const
{
    if (const auto cached = desktopFileCache.constFind(appName); cached != desktopFileCache.constEnd()) {
        return cached.value();
    }
    DesktopFileMatches result;
    if (QFileInfo(appName).isAbsolute()) {
        const QString resolved = appName.endsWith(QLatin1String(".desktop"))
                                     ? appName : appName + QLatin1String(".desktop");
        if (QFile::exists(resolved)) {
            result.candidates.append(resolved);
            desktopFileCache.insert(appName, result);
            return result;
        }
    }

    const QString desktopName = appName.endsWith(QLatin1String(".desktop"))
                                    ? appName : appName + QLatin1String(".desktop");
    for (const auto &location : desktopFileLocations()) {
        if (QFileInfo(location.path).fileName().compare(desktopName, Qt::CaseInsensitive) == 0) {
            if (location.maskingFile.isEmpty()) {
                result.candidates.append(location.path);
            } else {
                // The lower copy supplies the requested basename, but the higher copy
                // supplies the desktop entry. Changes to either can affect this lookup.
                result.watchFiles.append(location.path);
                result.candidates.append(location.maskingFile);
            }
            break;
        }
    }
    if (result.candidates.isEmpty()) {
        buildDesktopFileIndex();
        const QString key = appName.toLower();
        result = executableIndex.value(key);
        if (result.candidates.isEmpty() && result.watchFiles.isEmpty()) {
            const QString executable = QStandardPaths::findExecutable(appName, defaultPath);
            if (!executable.isEmpty()) {
                result.candidates.append(executable);
            } else {
                // A shortened desktop name is an alias only when no executable matches.
                result = suffixIndex.value(key);
            }
        }
    }
    desktopFileCache.insert(appName, result);
    return result;
}

const QList<LauncherModel::DesktopFileLocation> &LauncherModel::desktopFileLocations() const
{
    if (cachedDesktopFiles) {
        return *cachedDesktopFiles;
    }
    auto &locations = cachedDesktopFiles.emplace();
    QHash<QString, QString> effectivePathById;
    const QStringList roots = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    for (const QString &root : roots) {
        const QDir applications(root);
        QStringList paths;
        QDirIterator iterator(root, {QStringLiteral("*.desktop")}, QDir::Files, QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            paths.append(iterator.next());
        }
        paths.sort();
        for (const QString &path : std::as_const(paths)) {
            // XDG directory precedence applies to the whole desktop ID, even when the
            // higher-priority copy is hidden or no longer declares the same Exec.
            const QString id = applications.relativeFilePath(path).replace(QLatin1Char('/'), QLatin1Char('-'));
            const QString maskingFile = effectivePathById.value(id);
            if (maskingFile.isEmpty()) {
                effectivePathById.insert(id, path);
            }
            locations.append({path, maskingFile});
        }
    }
    return locations;
}

void LauncherModel::buildDesktopFileIndex() const
{
    if (desktopFileIndexBuilt) {
        return;
    }
    desktopFileIndexBuilt = true;
    for (const auto &location : desktopFileLocations()) {
        auto addMatch = [&](DesktopFileMatches &matches) {
            if (location.maskingFile.isEmpty()) {
                matches.candidates.append(location.path);
            } else if (!matches.watchFiles.contains(location.maskingFile)) {
                // The override may omit Exec or use a different command. Watch it,
                // but do not launch either copy via a key only the masked file had.
                matches.watchFiles.append(location.maskingFile);
            }
        };

        const QString suffix = QFileInfo(location.path).completeBaseName().section(QLatin1Char('.'), -1).toLower();
        if (!suffix.isEmpty()) {
            addMatch(suffixIndex[suffix]);
        }
        QFile file(location.path);
        if (file.open(QFile::ReadOnly | QFile::Text)) {
            const QString exec = desktopEntryValue(QString::fromUtf8(file.readAll()), QStringLiteral("Exec"), lang);
            const QString command = QFileInfo(QProcess::splitCommand(exec).value(0)).fileName().toLower();
            if (!command.isEmpty()) {
                addMatch(executableIndex[command]);
            }
        }
    }
}

void LauncherModel::clearDesktopFileCaches()
{
    cachedDesktopFiles.reset();
    desktopFileCache.clear();
    executableIndex.clear();
    suffixIndex.clear();
    desktopFileIndexBuilt = false;
}

ItemInfo LauncherModel::getDesktopFileInfo(const QString &path) const
{
    if (!path.endsWith(QLatin1String(".desktop"))) {
        const QString name = QFileInfo(path).fileName();
        return {.name = name, .iconName = name, .exec = path, .terminal = true};
    }
    QFile file(path);
    if (!file.open(QFile::ReadOnly | QFile::Text)) {
        return {};
    }
    const QString text = QString::fromUtf8(file.readAll());
    const QString type = desktopEntryValue(text, QStringLiteral("Type"), lang);
    const bool hidden = desktopEntryValue(text, QStringLiteral("Hidden"), lang)
                            .compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
    if (type != QLatin1String("Application") || hidden) {
        return {};
    }
    const QString tryExec = LauncherParser::decodeDesktopString(desktopEntryValue(text, QStringLiteral("TryExec"), lang));
    if (!tryExec.isEmpty() && QStandardPaths::findExecutable(tryExec, defaultPath).isEmpty()) {
        return {};
    }

    ItemInfo item;
    // Name, Comment and Icon are Desktop Entry strings, so decode escapes such as \s.
    // %c expands to the full Name; dropping the "MX " prefix only affects the label.
    const QString fullName = LauncherParser::decodeDesktopString(desktopEntryValue(text, QStringLiteral("Name"), lang));
    static const QRegularExpression mxPrefix(QStringLiteral("^MX "));
    item.name = fullName.trimmed().remove(mxPrefix);
    item.comment = LauncherParser::decodeDesktopString(desktopEntryValue(text, QStringLiteral("Comment"), lang));
    item.iconName = LauncherParser::decodeDesktopString(desktopEntryValue(text, QStringLiteral("Icon"), lang));
    item.terminal = desktopEntryValue(text, QStringLiteral("Terminal"), lang)
                        .compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
    item.workingDirectory = LauncherParser::decodeDesktopString(desktopEntryValue(text, QStringLiteral("Path"), lang));
    if (item.name.isEmpty()
        || !LauncherParser::parseDesktopExec(desktopEntryValue(text, QStringLiteral("Exec"), lang), fullName,
                                             item.iconName, path, &item.exec, &item.execArgs)) {
        return {};
    }
    return item;
}

bool LauncherModel::readFile(const QString &path, bool reportErrors)
{
    auto report = [this, reportErrors](const QString &title, const QString &message) {
        if (reportErrors) {
            emit errorOccurred(title, message);
        }
        setReloadMessage(message);
    };
    if (!QFile::exists(path)) {
        report(QCoreApplication::translate("MainWindow", "File Not Found"), QCoreApplication::translate("MainWindow", "The file %1 does not exist.").arg(path));
        return false;
    }
    fileLocation = QFileInfo(path).path();
    QSettings iniSettings(path, QSettings::IniFormat);
    const bool isIni = iniSettings.status() == QSettings::NoError
                       && iniSettings.contains(QStringLiteral("Categories/list"));
    LauncherParser::ParseResult parsed;
    if (isIni) {
        parsed = LauncherParser::parseIni(iniSettings, lang);
    } else {
        QFile file(path);
        if (!file.open(QFile::ReadOnly | QFile::Text)) {
            report(QCoreApplication::translate("MainWindow", "File Open Error"), QCoreApplication::translate("MainWindow", "Could not open file: ") + path);
            return false;
        }
        parsed = LauncherParser::parse(file.readAll(), lang);
    }
    if (parsed.items.isEmpty()) {
        report(QCoreApplication::translate("MainWindow", "Parse Error"), QCoreApplication::translate("MainWindow", "The file %1 contains no recognizable launcher entries.").arg(path));
        return false;
    }

    clearDesktopFileCaches();
    QVector<ItemInfo> items;
    QStringList newCategories;
    QHash<QString, QStringList> desktopFilesByApp;
    QStringList filesToWatch;
    for (const auto &parsedItem : parsed.items) {
        const auto matches = desktopFileCandidates(parsedItem.appName);
        QStringList paths = matches.watchFiles;
        ItemInfo item;
        for (const QString &candidate : matches.candidates) {
            if (candidate.endsWith(QLatin1String(".desktop"))) {
                paths.append(candidate);
            }
            item = getDesktopFileInfo(candidate);
            if (!item.name.isEmpty()) {
                break;
            }
        }
        // Keep watching the parent of each missing candidate while an alternate is in use.
        const QStringList previous = lastDesktopFilesByApp.value(parsedItem.appName);
        for (const QString &previousPath : previous) {
            if (!QFileInfo::exists(previousPath)) {
                paths.append(previousPath);
            }
        }
        if (!paths.isEmpty()) {
            paths.removeDuplicates();
            desktopFilesByApp.insert(parsedItem.appName, paths);
            filesToWatch.append(paths);
        }
        if (item.name.isEmpty()) {
            continue;
        }
        item.root = parsedItem.root;
        item.user = parsedItem.user;
        item.terminal = item.terminal || parsedItem.terminal;
        item.category = parsedItem.category;
        if (!parsedItem.alias.isEmpty()) {
            item.name = parsedItem.alias;
        }
        items.append(item);
        if (!newCategories.contains(item.category)) {
            newCategories.append(item.category);
        }
    }
    if (items.isEmpty()) {
        // Keep showing the last usable list, and add watches for the entries this one
        // resolved to: un-hiding one in place (e.g. removing Hidden=true) must still trigger
        // a reload. The previous watches stay too, so a desktop file that is missing for now
        // is noticed when it reappears; the next successful reload drops what is obsolete.
        lastDesktopFilesByApp.insert(desktopFilesByApp);
        watchDesktopFiles(watchedDesktopPaths + filesToWatch);
        report(QCoreApplication::translate("MainWindow", "Parse Error"), QCoreApplication::translate("MainWindow", "None of the entries in %1 match an installed application.").arg(path));
        return false;
    }

    const QString newTheme = parsed.iconTheme;
    const QString effectiveOldTheme = iconTheme.isEmpty() ? defaultIconTheme : iconTheme;
    const QString effectiveNewTheme = newTheme.isEmpty() ? defaultIconTheme : newTheme;
    if (effectiveOldTheme != effectiveNewTheme) {
        IconLoader::clearCache();
    }
    iconTheme = newTheme;
    QIcon::setThemeName(effectiveNewTheme);

    lastDesktopFilesByApp = std::move(desktopFilesByApp);
    watchDesktopFiles(filesToWatch);
    beginResetModel();
    allItems = std::move(items);
    visibleRows.clear();
    endResetModel();
    // Row zero represents the aggregate. Restore a real category by name if its
    // position moved on reload. indexOf() returns -1 when that category disappeared.
    const int newIndex = selectedIndex == 0 ? 0
                                            : static_cast<int>(newCategories.indexOf(categoryNames.at(selectedIndex)) + 1);
    newCategories.prepend(QCoreApplication::translate("MainWindow", "All launchers"));
    categoryNames = std::move(newCategories);
    if (newIndex != selectedIndex) {
        selectedIndex = newIndex;
        emit selectedCategoryIndexChanged();
    }
    launcherTitle = parsed.name;
    launcherDescription = parsed.comment;
    launcherCustomName = QFileInfo(path).completeBaseName();

    iconProvider.clear();
    ++iconRevision;
    const QIcon fallback = QIcon::fromTheme(QStringLiteral("applications-utilities"),
                                            QIcon(QStringLiteral(":/qt/qml/CustomToolbox/icons/custom-toolbox.svg")));
    for (int i = 0; i < allItems.size(); ++i) {
        const QIcon icon = IconLoader::loadIcon(allItems.at(i).iconName);
        iconProvider.insert(QString::number(i), icon.isNull() ? fallback : icon);
    }
    setReloadMessage({});
    emit categoriesChanged();
    emit launcherChanged();
    refilter();
    return true;
}

QString LauncherModel::invokingUser()
{
    // Launchers and editors marked user must not run as root, so an account with UID 0
    // (e.g. a toolbox elevated again from a root shell) doesn't count as an answer.
    auto nonRootName = [](const passwd *entry) -> QString {
        return entry && entry->pw_uid != 0 ? QString::fromLocal8Bit(entry->pw_name) : QString();
    };
    for (const char *variable : {"PKEXEC_UID", "SUDO_UID"}) {
        bool ok = false;
        const uint uid = qgetenv(variable).toUInt(&ok);
        if (ok) {
            if (const QString name = nonRootName(getpwuid(uid)); !name.isEmpty()) {
                return name;
            }
        }
    }
    const QByteArray sudoUser = qgetenv("SUDO_USER");
    return sudoUser.isEmpty() ? QString() : nonRootName(getpwnam(sudoUser.constData()));
}

bool LauncherModel::prepareCommand(const ItemInfo &item, QString *program, QStringList *arguments,
                                   QString *workingDirectory, QString *errorMessage) const
{
    if (item.exec.isEmpty()) {
        *errorMessage = QCoreApplication::translate("MainWindow", "Command is empty. Cannot execute.");
        return false;
    }
    QString launchProgram = item.exec;
    QStringList launchArguments = item.execArgs;
    QString launchDirectory = item.workingDirectory;
    // pkexec normally starts the command in the target user's home directory. For an Exec
    // line that already runs pkexec, ask it to keep the working directory rather than
    // wrapping the command in env, which would change the program Polkit authorizes.
    if (!launchDirectory.isEmpty() && isPkexecProgram(launchProgram)
        && !launchArguments.contains(QLatin1String("--keep-cwd"))) {
        launchArguments.prepend(QStringLiteral("--keep-cwd"));
    }
    // The terminal runs as whoever the launcher runs as, so a root launch needs a trusted one.
    const bool runsAsRoot = getuid() == 0 ? !item.user : item.root;
    if (item.terminal
        && !terminalCommand(QStringList {launchProgram} + launchArguments, runsAsRoot, &launchProgram,
                            &launchArguments, errorMessage)) {
        return false;
    }
    QStringList environment {QStringLiteral("env"), QStringLiteral("DISPLAY=") + qEnvironmentVariable("DISPLAY"),
                             QStringLiteral("XAUTHORITY=")
                                 + qEnvironmentVariable("XAUTHORITY", QDir::homePath() + QStringLiteral("/.Xauthority"))};
    // The root and user flags already run env under pkexec, so it applies the working
    // directory after elevation, which may reach directories the caller cannot.
    if (!item.workingDirectory.isEmpty()) {
        environment.insert(1, QStringLiteral("--chdir=") + item.workingDirectory);
    }
    if (item.root && getuid() != 0) {
        launchArguments.prepend(launchProgram);
        launchArguments = environment + launchArguments;
        launchProgram = QStringLiteral("pkexec");
        launchDirectory.clear();
    } else if (item.user && getuid() == 0) {
        const QString user = invokingUser();
        const QString home = homeDirectoryForUser(user);
        if (user.isEmpty() || home.isEmpty()) {
            *errorMessage = QCoreApplication::translate("MainWindow", "Could not determine the unprivileged user. Refusing to run this launcher as root.");
            return false;
        }
        environment.last() = QStringLiteral("XAUTHORITY=")
                             + qEnvironmentVariable("XAUTHORITY", home + QStringLiteral("/.Xauthority"));
        launchArguments.prepend(launchProgram);
        launchArguments = QStringList {QStringLiteral("--user"), user} + environment + launchArguments;
        launchProgram = QStringLiteral("pkexec");
        launchDirectory.clear();
    }
    errorMessage->clear();
    *program = launchProgram;
    *arguments = launchArguments;
    *workingDirectory = launchDirectory;
    return true;
}

void LauncherModel::launch(int sourceIndex)
{
    if (sourceIndex < 0 || sourceIndex >= allItems.size()) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Execution Error"), QCoreApplication::translate("MainWindow", "The selected launcher is no longer available."));
        return;
    }
    QString program;
    QStringList arguments;
    QString workingDirectory;
    QString error;
    if (!prepareCommand(allItems.at(sourceIndex), &program, &arguments, &workingDirectory, &error)) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Execution Error"), error);
        return;
    }
    const QString trackingKey = allItems.at(sourceIndex).workingDirectory + QChar() + program + QChar()
                                + arguments.join(QChar());
    const qint64 runningProcessId = runningLaunchers.value(trackingKey);
    if (runningProcessId < 0
        || (runningProcessId > 0 && isProcessRunning(runningProcessId))) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Launcher already running"),
                           QCoreApplication::translate("MainWindow", "%1 is already running.")
                               .arg(allItems.at(sourceIndex).name));
        return;
    }
    runningLaunchers.remove(trackingKey);

    if (isPkexecProgram(program) || hideGui) {
        runningLaunchers.insert(trackingKey, -1);
        runTracked(program, arguments, trackingKey, workingDirectory);
        return;
    }
    qint64 processId = 0;
    if (!QProcess::startDetached(program, arguments, workingDirectory, &processId)) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Execution Error"), QCoreApplication::translate("MainWindow", "Failed to start program: %1").arg(program));
    } else if (processId > 0) {
        runningLaunchers.insert(trackingKey, processId);
    }
}

LauncherModel::~LauncherModel()
{
    // A running QProcess's destructor kills its child and then blocks for up to 30 seconds
    // waiting for it. Launched applications must outlive the toolbox, and an authenticated
    // pkexec child can't be signaled by an unprivileged toolbox anyway, so release them:
    // each one is deleted once it stops running (its child exited or failed to start),
    // or leaked if the toolbox exits first.
    const auto processes = findChildren<QProcess *>(Qt::FindDirectChildrenOnly);
    for (QProcess *process : processes) {
        if (process->state() == QProcess::NotRunning) {
            continue;
        }
        process->disconnect(this);
        process->setParent(nullptr);
        connect(process, &QProcess::stateChanged, process, [process](QProcess::ProcessState state) {
            if (state == QProcess::NotRunning) {
                process->deleteLater();
            }
        });
    }
}

void LauncherModel::runTracked(const QString &program, const QStringList &arguments,
                               const QString &trackingKey, const QString &workingDirectory)
{
    if (hideGui) {
        emit hideRequested();
    }
    const QString command = commandDescription(program, arguments);
    const bool isPkexec = isPkexecProgram(program);
    auto *process = new QProcess(this);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    process->setWorkingDirectory(workingDirectory);
    connect(process, &QProcess::started, this, [this, process, trackingKey] {
        if (!trackingKey.isEmpty()) {
            runningLaunchers.insert(trackingKey, process->processId());
        }
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, command, trackingKey](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    runningLaunchers.remove(trackingKey);
                    process->deleteLater();
                    if (hideGui) {
                        emit showRequested();
                    }
                    emit errorOccurred(QCoreApplication::translate("MainWindow", "Execution Error"), QCoreApplication::translate("MainWindow", "Failed to start command: %1").arg(command));
                }
            });
    connect(process, &QProcess::finished, this,
            [this, process, command, isPkexec, trackingKey](int exitCode, QProcess::ExitStatus status) {
                runningLaunchers.remove(trackingKey);
                process->deleteLater();
                if (hideGui) {
                    emit showRequested();
                }
                const bool declined = isPkexec && exitCode == 126;
                if (status != QProcess::NormalExit || (exitCode != 0 && !declined)) {
                    emit errorOccurred(QCoreApplication::translate("MainWindow", "Execution Error"), QCoreApplication::translate("MainWindow", "Failed to execute command: %1").arg(command));
                }
            });
    process->start(program, arguments);
}

QString LauncherModel::getDefaultEditor() const
{
    QProcess process;
    process.start(QStringLiteral("xdg-mime"), {QStringLiteral("query"), QStringLiteral("default"),
                                                QStringLiteral("text/plain")});
    if (!process.waitForFinished(3000) || process.exitCode() != 0) {
        return QStringLiteral("nano");
    }
    const QString desktopFile = QStandardPaths::locate(QStandardPaths::ApplicationsLocation,
                                                        QString::fromUtf8(process.readAllStandardOutput()).trimmed());
    QFile file(desktopFile);
    if (!file.open(QFile::ReadOnly | QFile::Text)) {
        return QStringLiteral("nano");
    }
    QTextStream stream(&file);
    QString line;
    while (stream.readLineInto(&line)) {
        if (line.startsWith(QLatin1String("Exec="))) {
            static const QRegularExpression fields(QStringLiteral(" %[a-zA-Z]"));
            return line.mid(5).remove(fields).trimmed();
        }
    }
    return QStringLiteral("nano");
}

bool LauncherModel::prepareEditorCommand(const QString &editor, QString *program, QStringList *arguments,
                                         QString *errorMessage) const
{
    QStringList parts = QProcess::splitCommand(editor);
    if (parts.isEmpty()) {
        *errorMessage = QCoreApplication::translate("MainWindow", "Editor command is empty.");
        return false;
    }
    QString editorProgram = parts.takeFirst();
    const QString editorName = QFileInfo(editorProgram).baseName();
    static const QRegularExpression elevates(QStringLiteral(R"(\b(kate|kwrite|featherpad|code|codium)$)"));
    static const QRegularExpression cli(QStringLiteral(R"(\b(nano|vi|vim|nvim|micro|emacs)\b)"));
    const bool selfElevating = elevates.match(editorName).hasMatch();
    parts << fileName;
    bool needsElevation = false;
    if (!selfElevating) {
        const QFileInfo info(fileName);
        needsElevation = info.exists() ? !info.isWritable() : !QFileInfo(info.path()).isWritable();
    }
    // A terminal hosting an editor that runs as root (here or through pkexec) must be trusted.
    if (cli.match(editorName).hasMatch()
        && !terminalCommand(QStringList {editorProgram} + parts, getuid() == 0 || needsElevation, &editorProgram,
                            &parts, errorMessage)) {
        return false;
    }
    QStringList environment {QStringLiteral("env"), QStringLiteral("DISPLAY=") + qEnvironmentVariable("DISPLAY"),
                             QStringLiteral("XAUTHORITY=")
                                 + qEnvironmentVariable("XAUTHORITY", QDir::homePath() + QStringLiteral("/.Xauthority"))};
    if (getuid() == 0 && selfElevating) {
        const QString user = invokingUser();
        const QString home = homeDirectoryForUser(user);
        if (user.isEmpty() || home.isEmpty()) {
            *errorMessage = QCoreApplication::translate("MainWindow", "Could not determine the unprivileged user. Refusing to launch the editor as root.");
            return false;
        }
        environment[2] = QStringLiteral("XAUTHORITY=")
                         + qEnvironmentVariable("XAUTHORITY", home + QStringLiteral("/.Xauthority"));
        parts.prepend(editorProgram);
        parts = QStringList {QStringLiteral("--user"), user} + environment + parts;
        editorProgram = QStringLiteral("pkexec");
    } else if (needsElevation) {
        parts.prepend(editorProgram);
        parts = environment + parts;
        editorProgram = QStringLiteral("pkexec");
    }
    errorMessage->clear();
    *program = editorProgram;
    *arguments = parts;
    return true;
}

void LauncherModel::edit()
{
    const QString configuredProgram = QProcess::splitCommand(guiEditor).value(0);
    const bool useDefault = guiEditor.isEmpty() || configuredProgram.isEmpty()
                            || QStandardPaths::findExecutable(configuredProgram, defaultPath).isEmpty();
    const QString editor = useDefault ? getDefaultEditor() : guiEditor;
    QString program;
    QStringList arguments;
    QString error;
    if (!prepareEditorCommand(editor, &program, &arguments, &error)) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Error"), error);
        return;
    }
    if (isPkexecProgram(program)) {
        runTracked(program, arguments);
    } else if (!QProcess::startDetached(program, arguments)) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Error"), QCoreApplication::translate("MainWindow", "Failed to launch the editor."));
    }
    watchFile(fileName);
}

void LauncherModel::openHelp()
{
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(Config::HelpFile))) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Help"), QCoreApplication::translate("MainWindow", "Could not open %1.").arg(Config::HelpFile));
    }
}

void LauncherModel::openLicense()
{
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(Config::LicenseFile))) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "Error"), QCoreApplication::translate("MainWindow", "Could not open %1.").arg(Config::LicenseFile));
    }
}

bool LauncherModel::prepareAppImageStartup(const AppImage &image)
{
    const QFileInfo program(image.executable);
    const QString bundle = QFileInfo(image.bundle).canonicalFilePath();
    if (bundle.isEmpty() || !program.isAbsolute() || !program.isFile() || !program.isExecutable()
        || program.canonicalFilePath().startsWith(bundle + '/')) {
        return false;
    }
    startupProgram = program.absoluteFilePath();
    const QString source = QFileInfo(fileName).canonicalFilePath();
    if (!source.startsWith(bundle + '/')) {
        return !source.isEmpty();
    }

    // AppImage mount paths change on every launch. Open the same persistent
    // copy for editing, file watching and startup, preserving user changes.
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString path = data + "/bundled" + source.mid(bundle.size());
    const QFileInfo copy(path);
    if (data.isEmpty() || !QDir().mkpath(copy.absolutePath())) {
        return false;
    }
    if (!copy.exists() && !QFile::copy(source, path)) {
        return false;
    }
    if (!QFileInfo(path).isFile() || !QFileInfo(path).isReadable()) {
        return false;
    }
    fileName = path;
    return true;
}

// The autostart entry is identified by the list path it executes (fileName is absolute),
// not by its symlink target, so retargeting a symlinked list keeps the same entry.
QString LauncherModel::autostartSourceHash() const
{
    return QString::fromLatin1(QCryptographicHash::hash(fileName.toUtf8(), QCryptographicHash::Sha256).toHex());
}

// Earlier releases hashed the canonical path; used only to migrate those entries.
QString LauncherModel::canonicalAutostartSourceHash() const
{
    const QString canonical = QFileInfo(fileName).canonicalFilePath();
    return QString::fromLatin1(
        QCryptographicHash::hash((canonical.isEmpty() ? fileName : canonical).toUtf8(), QCryptographicHash::Sha256)
            .toHex());
}

QString LauncherModel::autostartFilePath(const QString &sourceHash) const
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/autostart/custom-toolbox-")
           + (sourceHash.isEmpty() ? autostartSourceHash() : sourceHash).left(16) + QStringLiteral(".desktop");
}

bool LauncherModel::isManagedAutostartFile(const QString &path, const QString &sourceHash) const
{
    QSettings settings(path, QSettings::IniFormat);
    return QFile::exists(path) && settings.status() == QSettings::NoError
           && settings.value(QStringLiteral("Desktop Entry/X-Custom-Toolbox-Managed")).toBool()
           && settings.value(QStringLiteral("Desktop Entry/X-Custom-Toolbox-Source-SHA256")).toString()
                  == (sourceHash.isEmpty() ? autostartSourceHash() : sourceHash);
}

bool LauncherModel::autostartRunsThisList(const QString &path, QString *managedProgram) const
{
    QFile file(path);
    if (!file.open(QFile::ReadOnly | QFile::Text)) {
        return false;
    }
    const QString exec = LauncherParser::extractLocalizedValue(QString::fromUtf8(file.readAll()),
                                                               QStringLiteral("Exec"), lang);
    QString program;
    QStringList arguments;
    if (!LauncherParser::parseDesktopExec(exec, {}, {}, path, &program, &arguments)
        || arguments != QStringList {fileName}) {
        return false;
    }
    if (managedProgram) {
        *managedProgram = program;
        return true;
    }
    return program == startupProgram || program == QLatin1String("custom-toolbox");
}

bool LauncherModel::isLegacyAutostartFile(const QString &path) const
{
    if (!QFile::exists(path)) {
        return false;
    }
    if (autostartRunsThisList(path)) {
        return true;
    }
    QSettings settings(path, QSettings::IniFormat);
    const QStringList parts = QProcess::splitCommand(settings.value(QStringLiteral("Desktop Entry/Exec")).toString());
    if (settings.status() != QSettings::NoError || parts.size() < 2
        || parts.first() != QLatin1String("custom-toolbox")) {
        return false;
    }
    // Legacy entries recorded the list path as it was opened. Match only that path: through a
    // symlink with the same name, the target's entry would otherwise move to the symlink.
    const QString listPath = parts.mid(1).join(QLatin1Char(' '));
    return listPath == QFileInfo(fileName).absoluteFilePath();
}

bool LauncherModel::writeAutostartFile(QString *errorMessage) const
{
    const QString path = autostartFilePath();
    if (QFile::exists(path) && !isManagedAutostartFile(path)) {
        *errorMessage = QCoreApplication::translate("MainWindow", "Refusing to overwrite a non-Custom Toolbox autostart file: %1").arg(path);
        return false;
    }
    auto escape = [](QString value) {
        value.replace('\\', QStringLiteral("\\\\"));
        value.replace('\n', QStringLiteral("\\n"));
        value.replace('\r', QStringLiteral("\\r"));
        value.replace('\t', QStringLiteral("\\t"));
        return value;
    };
    auto quote = [](QString value) {
        value.replace('\\', QStringLiteral("\\\\"));
        value.replace('"', QStringLiteral("\\\""));
        value.replace('$', QStringLiteral("\\$"));
        value.replace('%', QStringLiteral("%%"));
        value.replace('`', QStringLiteral("\\`"));
        return QLatin1Char('"') + value + QLatin1Char('"');
    };
    QSaveFile file(path);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        *errorMessage = QCoreApplication::translate("MainWindow", "Could not write file: %1").arg(path);
        return false;
    }
    const QString executable = startupProgram == "custom-toolbox" ? startupProgram : escape(quote(startupProgram));
    QTextStream stream(&file);
    stream << "[Desktop Entry]\nName=" << escape(launcherTitle)
           << "\nComment=" << escape(launcherDescription)
           << "\nExec=" << executable << QLatin1Char(' ') << escape(quote(fileName))
           << "\nTerminal=false\nType=Application\nIcon=custom-toolbox\nCategories=XFCE;System\n"
              "StartupNotify=false\nX-Custom-Toolbox-Managed=true\nX-Custom-Toolbox-Source-SHA256="
           << autostartSourceHash() << '\n';
    if (!file.commit()) {
        *errorMessage = QCoreApplication::translate("MainWindow", "Could not write file: %1").arg(path);
        return false;
    }
    errorMessage->clear();
    return true;
}

void LauncherModel::migrateLegacyAutostart()
{
    const QString directory = QFileInfo(autostartFilePath()).absolutePath();
    const QFileInfo info(fileName);
    for (const QString &name : {launcherCustomName, info.baseName()}) {
        const QString legacyPath = QDir(directory).filePath(name + QStringLiteral(".desktop"));
        if (legacyPath == autostartFilePath() || !isLegacyAutostartFile(legacyPath)) {
            continue;
        }
        QString error;
        if (writeAutostartFile(&error)) {
            if (!QFile::remove(legacyPath)) {
                qWarning() << "Could not remove migrated legacy autostart file:" << legacyPath;
            }
        } else {
            qWarning() << error;
        }
    }

    // An entry named by the old canonical hash may belong to the symlink target or to
    // another symlink to it; migrate it only if it starts this exact list path.
    const QString canonicalHash = canonicalAutostartSourceHash();
    const QString canonicalPath = autostartFilePath(canonicalHash);
    if (canonicalPath == autostartFilePath() || !isManagedAutostartFile(canonicalPath, canonicalHash)
        || !autostartRunsThisList(canonicalPath)) {
        return;
    }
    QString error;
    if (writeAutostartFile(&error)) {
        if (!QFile::remove(canonicalPath)) {
            qWarning() << "Could not remove migrated autostart file:" << canonicalPath;
        }
    } else {
        qWarning() << error;
    }
}

void LauncherModel::setStartupEnabled(bool enabled)
{
    if (startupProgram.isEmpty() || startupState == enabled) {
        return;
    }
    const QString directory = QFileInfo(autostartFilePath()).absolutePath();
    QString error;
    bool success = true;
    if (enabled) {
        success = (QDir(directory).exists() || QDir().mkpath(directory)) && writeAutostartFile(&error);
        if (!success && error.isEmpty()) {
            error = QCoreApplication::translate("MainWindow", "Could not create directory: %1").arg(directory);
        }
    } else if (isManagedAutostartFile(autostartFilePath())) {
        success = QFile::remove(autostartFilePath());
        if (!success) {
            error = QCoreApplication::translate("MainWindow", "Could not remove file: %1").arg(autostartFilePath());
        }
    }
    if (!success) {
        emit errorOccurred(QCoreApplication::translate("MainWindow", "File Open Error"), error);
        emit startupEnabledChanged();
        return;
    }
    startupState = enabled;
    emit startupEnabledChanged();
}

void LauncherModel::handleFileChanged(const QString &path)
{
    if (path == fileName) {
        watchFile(fileName);
        fileReloadTimer.start();
    } else if (watchedDesktopPaths.contains(path)) {
        // Replacing a file drops its watch; restore it so later edits are still seen.
        fileWatcher.removePath(path);
        if (QFile::exists(path) && !fileWatcher.addPath(path)) {
            qWarning() << "Failed to add watch for desktop file:" << path;
        }
        fileReloadTimer.start();
    }
}

void LauncherModel::handleDirectoryChanged(const QString &path)
{
    if (desktopApplicationDirs.contains(path) || watchedDesktopPaths.contains(path) || path == fileLocation) {
        if (path == fileLocation && QFile::exists(fileName)) {
            watchFile(fileName);
        }
        fileReloadTimer.start();
    }
}

void LauncherModel::refreshIfFileChanged()
{
    if (!QFile::exists(fileName) || !readFile(fileName, false)) {
        setReloadMessage(QCoreApplication::translate("MainWindow", "Could not reload the configuration. The previous configuration is still in use."));
    }
}

void LauncherModel::setReloadMessage(const QString &message)
{
    if (reloadStatusMessage == message) {
        return;
    }
    reloadStatusMessage = message;
    emit reloadMessageChanged();
}

void LauncherModel::watchFile(const QString &path)
{
    if (path.isEmpty()) {
        return;
    }
    if (fileWatcher.files().contains(path)) {
        fileWatcher.removePath(path);
    }
    if (QFile::exists(path) && !fileWatcher.addPath(path)) {
        qWarning() << "Failed to add watch for file:" << path;
    }
    if (!fileLocation.isEmpty() && !fileWatcher.directories().contains(fileLocation)
        && !fileWatcher.addPath(fileLocation)) {
        qWarning() << "Failed to add watch for directory:" << fileLocation;
    }
}

// Watch the desktop files the list resolved to, plus their directories (which may be
// subdirectories of the application directories), so in-place edits and replacements
// of an entry's Name, Exec, etc. reload the launcher.
void LauncherModel::watchDesktopFiles(const QStringList &files)
{
    QStringList paths;
    for (const QString &file : files) {
        if (file.endsWith(QLatin1String(".desktop"))) {
            paths << file << QFileInfo(file).absolutePath();
        }
    }
    paths.removeDuplicates();
    for (const QString &path : std::as_const(watchedDesktopPaths)) {
        if (!paths.contains(path) && path != fileName && path != fileLocation
            && !desktopApplicationDirs.contains(path)) {
            fileWatcher.removePath(path);
        }
    }
    const QStringList watched = fileWatcher.files() + fileWatcher.directories();
    for (const QString &path : std::as_const(paths)) {
        if (!watched.contains(path) && QFileInfo::exists(path) && !fileWatcher.addPath(path)) {
            qWarning() << "Failed to add watch for desktop file path:" << path;
        }
    }
    watchedDesktopPaths = paths;
}

void LauncherModel::watchDesktopApplicationDirectories()
{
    desktopApplicationDirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    for (const QString &path : std::as_const(desktopApplicationDirs)) {
        if (!fileWatcher.directories().contains(path) && !fileWatcher.addPath(path)) {
            qWarning() << "Failed to add watch for application directory:" << path;
        }
    }
}
