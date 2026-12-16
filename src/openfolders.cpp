#include "openfolders.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#include "mounter.h"
#include "windows.h"

static const QString servicePrefix = QStringLiteral("org.omarchy.folio.OpenFolders.p");
static const QString objectPath = QStringLiteral("/org/omarchy/folio/OpenFolders");
static const QString interfaceName = QStringLiteral("org.omarchy.folio.OpenFolders");

static QString ownService() {
    return servicePrefix + QString::number(QCoreApplication::applicationPid());
}

OpenFoldersService::OpenFoldersService(Windows *windows, const QDBusConnection &bus, QObject *parent)
    : QDBusAbstractAdaptor(parent), m_windows(windows), m_bus(bus) {}

bool OpenFoldersService::registerOn(Windows *windows, QDBusConnection bus) {
    if (!bus.isConnected())
        return false;
    auto *object = new QObject(windows);
    new OpenFoldersService(windows, bus, object);
    if (bus.registerObject(objectPath, object)
        && bus.registerService(ownService()))
        return true;
    delete object;
    return false;
}

QStringList OpenFoldersService::Folders(QStringList &names, QList<qlonglong> &used) {
    QStringList paths;
    for (const OpenFolder &folder : m_windows->openFolders()) {
        paths << folder.path;
        names << folder.name;
        used << folder.used;
    }
    return paths;
}

QDBusMessage OpenFoldersService::showMessage(qint64 pid, const QString &folder, const QString &select) {
    QDBusMessage message = QDBusMessage::createMethodCall(servicePrefix + QString::number(pid), objectPath,
                                                          interfaceName, QStringLiteral("Show"));
    message << folder << select;
    return message;
}

bool OpenFoldersService::Show(const QString &folder, const QString &select, const QDBusMessage &message) {
    // Answered once the window is known, which can take the keyboard
    // arriving there.
    message.setDelayedReply(true);
    if (!folder.startsWith('/')) {
        m_bus.send(message.createReply(false));
        return false;
    }
    m_windows->showHere(folder, select, [bus = m_bus, message](bool shown) { bus.send(message.createReply(shown)); });
    return false;
}

OpenFolders::OpenFolders(const QDBusConnection &bus, QObject *parent) : QObject(parent), m_bus(bus) {
    readSources();
}

void OpenFolders::readSources() {
    QSettings settings;
    QStringList sources;
    for (const char *source : {"windows", "terminals", "obsidian"})
        if (settings.value(QStringLiteral("openFolders/") + source, true).toBool())
            sources << source;
    if (sources == m_sources)
        return;
    m_sources = sources;
    emit sourcesChanged();
}

void OpenFolders::offer(const QString &source, bool on) {
    {
        QSettings settings;
        settings.setValue("openFolders/" + source, on);
    }
    readSources();
    refresh();
}

void OpenFolders::refresh() {
    if (m_waiting > 0) {
        m_again = true;
        return;
    }
    if (!m_bus.isConnected())
        return;
    readSources();
    m_found.clear();
    // What's asked for is settled now, whatever's picked meanwhile.
    const bool windows = m_sources.contains("windows");
    if (m_others && windows)
        m_found << m_others();
    ++m_waiting;
    const QDBusMessage list = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ListNames"));
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(list, patience), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, windows] {
        watcher->deleteLater();
        const QDBusPendingReply<QStringList> reply = *watcher;
        if (windows && !reply.isError())
            for (const QString &name : reply.value())
                if (name.startsWith(servicePrefix) && (!m_others || name != ownService()))
                    ask(name);
        arrived();
    });
    if (m_proc.isEmpty())
        return;
    // Off the window's thread: there can be hundreds of processes.
    ++m_waiting;
    auto *terminals = new QFutureWatcher<QList<OpenFolder>>(this);
    connect(terminals, &QFutureWatcherBase::finished, this, [this, terminals] {
        terminals->deleteLater();
        m_found << terminals->result();
        arrived();
    });
    const QString obsidian = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/obsidian";
    terminals->setFuture(QtConcurrent::run([proc = m_proc, home = QDir::homePath(), obsidian, sources = m_sources] {
        QList<OpenFolder> found;
        if (sources.contains("terminals"))
            found << OpenFolders::terminals(home, proc);
        if (sources.contains("obsidian"))
            found << OpenFolders::notes(obsidian, proc);
        return found;
    }));
}

// Where `link` points, without looking at what's there.
static QString pointsTo(const QString &link) {
    char target[4096];
    const ssize_t size = readlink(QFile::encodeName(link).constData(), target, sizeof target);
    return size > 0 && size < ssize_t(sizeof target) ? QFile::decodeName(QByteArray(target, size)) : QString();
}

QList<OpenFolder> OpenFolders::terminals(const QString &home, const QString &proc, const QString &pts) {
    QList<OpenFolder> found;
    const QStringList processes = QDir(proc).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pid : processes) {
        if (!pid.at(0).isDigit())
            continue;
        QFile file(proc + '/' + pid + "/stat");
        if (!file.open(QIODevice::ReadOnly))
            continue;
        // Its name, in parentheses, can hold anything, parentheses too.
        const QByteArray stat = file.readAll();
        const QList<QByteArray> fields = stat.mid(stat.lastIndexOf(')') + 2).split(' ');
        if (fields.size() < 6)
            continue;
        // Each terminal has one shell (or whatever was started in its
        // place) leading its session.
        const QByteArray session = fields.at(3), foreground = fields.at(5);
        const uint tty = fields.at(4).toUInt();
        const uint major = (tty >> 8) & 0xfff, minor = (tty & 0xff) | ((tty >> 12) & 0xfff00);
        if (session != pid.toLatin1() || major < 136 || major > 143)
            continue;
        // Someone else's say nothing. A folder deleted since says so in its name.
        QString path = pointsTo(proc + '/' + QString::fromLatin1(foreground) + "/cwd");
        if (path.isEmpty())
            path = pointsTo(proc + '/' + pid + "/cwd");
        if (!path.startsWith('/') || path == "/" || path == home || path.endsWith(" (deleted)"))
            continue;
        struct stat device;
        qint64 used = 0;
        const QString terminal = pts + '/' + QString::number((major - 136) * 256 + minor);
        if (::stat(QFile::encodeName(terminal).constData(), &device) == 0)
            used = qint64(device.st_atim.tv_sec) * 1000 + device.st_atim.tv_nsec / 1000000;
        found << OpenFolder{path, {}, used};
    }
    return found;
}

static QJsonObject readObject(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The files in the tabs under `item` of a vault's layout, by the tab's id.
static void tabsIn(const QJsonObject &item, QList<std::pair<QString, QString>> &tabs) {
    if (item.value("type").toString() == "leaf") {
        const QString file = item.value("state")["state"]["file"].toString();
        if (!file.isEmpty())
            tabs.append({item.value("id").toString(), file});
    }
    for (const QJsonValue &child : item.value("children").toArray())
        tabsIn(child.toObject(), tabs);
}

QList<OpenFolder> OpenFolders::notes(const QString &config, const QString &proc) {
    // Electron's lock names the machine and the process holding it.
    const QString pid = pointsTo(config + "/SingletonLock").section('-', -1);
    if (pid.isEmpty() || !QFile::exists(proc + '/' + pid))
        return {};
    QList<OpenFolder> found;
    const QJsonObject vaults = readObject(config + "/obsidian.json").value("vaults").toObject();
    for (const QJsonValue &each : vaults) {
        const QString vault = QDir::cleanPath(each["path"].toString());
        // One on a server isn't read: it could hold up all the others.
        if (!each["open"].toBool() || !vault.startsWith('/') || vault.startsWith(Mounter::root() + '/'))
            continue;
        const QString layout = vault + "/.obsidian/workspace.json";
        const QJsonObject workspace = readObject(layout);
        // Not the side panes, which are about a note rather than one.
        QList<std::pair<QString, QString>> tabs;
        tabsIn(workspace.value("main").toObject(), tabs);
        tabsIn(workspace.value("floating").toObject(), tabs);
        const QJsonArray last = workspace.value("lastOpenFiles").toArray();
        for (const auto &[id, file] : std::as_const(tabs)) {
            const QString path = QDir::cleanPath(vault + '/' + file);
            if (!path.startsWith(vault + '/'))
                continue;
            qint64 used = 0;
            if (id == workspace.value("active").toString())
                used = QFileInfo(layout).lastModified().toMSecsSinceEpoch();
            else
                for (qsizetype i = 0; i < last.size() && !used; ++i)
                    if (last.at(i).toString() == file)
                        used = last.size() - i;
            found << OpenFolder{path.section('/', 0, -2), {}, used};
        }
    }
    return found;
}

void OpenFolders::ask(const QString &service) {
    ++m_waiting;
    QDBusMessage call = QDBusMessage::createMethodCall(service, objectPath, interfaceName, QStringLiteral("Folders"));
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, patience), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        const QDBusPendingReply<QStringList, QStringList, QList<qlonglong>> reply = *watcher;
        if (!reply.isError()) {
            const QStringList paths = reply.argumentAt<0>(), names = reply.argumentAt<1>();
            const QList<qlonglong> used = reply.argumentAt<2>();
            for (qsizetype i = 0; i < paths.size(); ++i)
                m_found << OpenFolder{paths.at(i), names.value(i), used.value(i)};
        }
        arrived();
    });
}

void OpenFolders::arrived() {
    if (--m_waiting > 0)
        return;
    // Shown together, once, so the rows don't move under the pointer.
    const QVariantList rows = OpenFolders::rows(std::exchange(m_found, {}), QDir::homePath());
    if (rows != m_folders) {
        m_folders = rows;
        emit changed();
    }
    if (std::exchange(m_again, false))
        refresh();
}

// Nothing is looked up on disk here: one of these can be on a server that's
// gone, and whether a folder is there is found out when it's opened.
QVariantList OpenFolders::rows(QList<OpenFolder> open, const QString &home) {
    std::stable_sort(open.begin(), open.end(),
                     [](const OpenFolder &a, const OpenFolder &b) { return a.used > b.used; });
    QList<OpenFolder> kept;
    QSet<QString> seen;
    QHash<QString, int> named;
    for (OpenFolder folder : std::as_const(open)) {
        if (!folder.path.startsWith('/'))
            continue;
        folder.path = QDir::cleanPath(folder.path);
        if (seen.contains(folder.path))
            continue;
        seen.insert(folder.path);
        if (folder.name.isEmpty())
            folder.name = folder.path == "/" ? folder.path : folder.path.section('/', -1);
        ++named[folder.name];
        kept << folder;
        if (kept.size() == most)
            break;
    }
    QVariantList rows;
    for (const OpenFolder &folder : std::as_const(kept)) {
        QString detail;
        if (named.value(folder.name) > 1) {
            detail = folder.path.section('/', 0, -2);
            if (detail.isEmpty())
                detail = QStringLiteral("/");
            else if (detail == home || detail.startsWith(home + '/'))
                detail = '~' + detail.mid(home.size());
        }
        rows << QVariantMap{{"name", folder.name}, {"path", folder.path}, {"icon", "folder"}, {"detail", detail}};
    }
    return rows;
}
