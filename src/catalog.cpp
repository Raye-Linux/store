// SPDX-License-Identifier: GPL-3.0-or-later
// The whole catalog: AppStream, the feeds, the listing rules and the
// ranking of rows. Long, but one model; split it when it gets an owner each.
// The C library first: its headers use names Qt turns into macros.
#include <appstream.h>

#include "catalog.h"
#include "language.h"
#include "alternatives.h"
#include "windowsprograms.h"

#include <AppStreamQt/branding.h>
#include <AppStreamQt/bundle.h>
#include <AppStreamQt/component.h>
#include <AppStreamQt/contentrating.h>
#include <AppStreamQt/developer.h>
#include <AppStreamQt/icon.h>
#include <AppStreamQt/image.h>
#include <AppStreamQt/launchable.h>
#include <AppStreamQt/pool.h>
#include <AppStreamQt/release-list.h>
#include <AppStreamQt/release.h>
#include <AppStreamQt/screenshot.h>
#include <AppStreamQt/video.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QProcess>
#include <QRegularExpression>
#include <QMap>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimeZone>
#include <QVariantMap>
#include <QtConcurrent>

#include <algorithm>
#include <climits>
#include <utility>

#include <dlfcn.h>
#include <sys/stat.h>

namespace {

const QString kShare = QStringLiteral("/usr/share/raye-store");
const QString kFeeds = QStringLiteral("/var/cache/raye-store/feeds");
// the feed files are small; anything bigger is not ours
constexpr qint64 kMaxFeedFile = 32 * 1024 * 1024;
constexpr int kMinIcon = 64;
constexpr int kEnoughRatings = 10;
constexpr int kMaxReleases = 10;

bool isPackageName(const QString &name)
{
    static const QRegularExpression package(QStringLiteral("^[a-z0-9][a-z0-9+.-]+$"));
    return package.match(name).hasMatch();
}

QByteArray readSmall(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxFeedFile)
        return {};
    return f.readAll();
}

// seconds since 1970 from a number (seconds or milliseconds) or ISO text
qint64 parseTime(const QJsonValue &v)
{
    if (v.isDouble()) {
        const double t = v.toDouble();
        if (!(t > 0))
            return 0;
        return qint64(t > 1e11 ? t / 1000 : t);
    }
    if (v.isString()) {
        const QDateTime d = QDateTime::fromString(v.toString(), Qt::ISODate);
        return d.isValid() ? qMax<qint64>(0, d.toSecsSinceEpoch()) : 0;
    }
    return 0;
}

QStringList words(const QString &folded)
{
    static const QRegularExpression sep(QStringLiteral("[^\\p{L}\\p{N}]+"));
    return folded.split(sep, Qt::SkipEmptyParts);
}

// Levenshtein distance of at most 1, with two swapped letters counted as one
bool withinOneEdit(const QString &a, const QString &b)
{
    const qsizetype la = a.size(), lb = b.size();
    if (qAbs(la - lb) > 1)
        return false;
    if (la == lb) {
        qsizetype first = -1, mismatches = 0;
        for (qsizetype i = 0; i < la; ++i) {
            if (a.at(i) != b.at(i)) {
                if (++mismatches == 1)
                    first = i;
            }
        }
        if (mismatches <= 1)
            return true;
        return mismatches == 2 && first + 1 < la && a.at(first) == b.at(first + 1) && a.at(first + 1) == b.at(first);
    }
    const QString &longer = la > lb ? a : b;
    const QString &shorter = la > lb ? b : a;
    qsizetype i = 0, j = 0;
    bool skipped = false;
    while (i < longer.size() && j < shorter.size()) {
        if (longer.at(i) == shorter.at(j)) {
            ++i;
            ++j;
        } else if (skipped) {
            return false;
        } else {
            skipped = true;
            ++i;
        }
    }
    return true;
}

bool nearMiss(const QString &query, const QString &candidate)
{
    if (withinOneEdit(query, candidate))
        return true;
    // still typing: the start of a longer name, with one typo
    for (qsizetype len = query.size() - 1; len <= query.size() + 1; ++len) {
        if (len < candidate.size() && withinOneEdit(query, candidate.left(len)))
            return true;
    }
    return false;
}

// the first letters of the words: "rc" for Raye Community
QString initialsOf(const QStringList &nameWords)
{
    QString out;
    for (const QString &w : nameWords)
        out += w.at(0);
    return out;
}

// every typed word starts a different word of the name, in any order; with
// typos, a word of 5 letters or more may be one letter off
bool wordsMatch(const QStringList &typed, const QStringList &nameWords, bool typos)
{
    QList<bool> used(nameWords.size(), false);
    for (const QString &t : typed) {
        bool found = false;
        for (qsizetype i = 0; i < nameWords.size() && !found; ++i) {
            if (used.at(i))
                continue;
            if (nameWords.at(i).startsWith(t) || (typos && t.size() >= 5 && nearMiss(t, nameWords.at(i)))) {
                used[i] = true;
                found = true;
            }
        }
        if (!found)
            return false;
    }
    return true;
}

QList<IconCandidate> iconCandidates(const AppStream::Component &c)
{
    QList<IconCandidate> out;
    for (const AppStream::Icon &icon : c.icons()) {
        IconCandidate ic;
        ic.width = int(icon.width());
        switch (icon.kind()) {
        case AppStream::Icon::KindCached:
            ic.kind = IconCandidate::Cached;
            ic.url = icon.url().toString();
            break;
        case AppStream::Icon::KindLocal:
            ic.kind = IconCandidate::Local;
            ic.url = icon.url().toString();
            break;
        case AppStream::Icon::KindRemote:
            ic.kind = IconCandidate::Remote;
            ic.url = icon.url().toString();
            break;
        case AppStream::Icon::KindStock:
            ic.kind = IconCandidate::Stock;
            ic.url = icon.name();
            break;
        default:
            continue;
        }
        out.append(ic);
    }
    return out;
}

void readScreenshots(const AppStream::Component &c, App &app)
{
    for (const AppStream::Screenshot &s : c.screenshotsAll()) {
        for (const AppStream::Video &v : s.videos()) {
            if (!v.url().isEmpty())
                app.videos.append(v.url().toString());
        }
        Screenshot shot;
        shot.caption = s.caption();
        int thumbWidth = 0;
        for (const AppStream::Image &image : s.images()) {
            const QString url = image.url().toString();
            if (url.isEmpty())
                continue;
            if (image.kind() == AppStream::Image::KindSource) {
                shot.full = url;
            } else if (image.kind() == AppStream::Image::KindThumbnail) {
                // the largest thumbnail up to the strip's 752 px
                const int w = int(image.width());
                if (shot.thumb.isEmpty() || (w <= 752 && w > thumbWidth)) {
                    shot.thumb = url;
                    thumbWidth = w;
                }
            }
        }
        if (shot.full.isEmpty())
            shot.full = shot.thumb;
        if (shot.thumb.isEmpty())
            shot.thumb = shot.full;
        if (shot.full.isEmpty())
            continue;
        // AppStream marks the one to show first
        if (s.isDefault())
            app.screenshots.prepend(shot);
        else
            app.screenshots.append(shot);
    }
    if (!app.screenshots.isEmpty())
        app.screenshot = app.screenshots.first().full;
}

void readReleases(const AppStream::Component &c, App &app)
{
    QList<AppStream::Release> list = c.releasesPlain().entries();
    std::stable_sort(list.begin(), list.end(), [](const AppStream::Release &a, const AppStream::Release &b) {
        return a.timestamp() > b.timestamp();
    });
    for (const AppStream::Release &r : list) {
        if (app.releases.size() == kMaxReleases)
            break;
        app.releases.append(Release{r.version(), r.timestamp(), r.description()});
    }
    if (!app.releases.isEmpty() && app.releases.first().date.isValid())
        app.updatedAt = qMax<qint64>(0, app.releases.first().date.toSecsSinceEpoch());
}

QStringList readKeywords(const AppStream::Component &c)
{
    QStringList out;
    if (GPtrArray *list = as_component_get_keywords(c.cPtr())) {
        for (guint i = 0; i < list->len; ++i)
            out.append(QString::fromUtf8(static_cast<const char *>(g_ptr_array_index(list, i))));
    }
    return out;
}

bool launcherHidden(const QString &desktopId)
{
    if (desktopId.isEmpty() || desktopId.contains(QLatin1Char('/')))
        return false;
    const QString path = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, desktopId);
    return !path.isEmpty() && desktopEntryHidden(readSmall(path));
}

App fromComponent(const AppStream::Component &c)
{
    App app;
    app.id = c.id();
    app.name = c.name();
    app.summary = c.summary();
    app.description = c.description();
    const IconChoice icon = pickIcon(iconCandidates(c));
    app.icon = icon.icon;
    app.iconSize = icon.size;
    if (app.iconSize == 0 && !app.icon.isEmpty() && !app.icon.contains(QLatin1Char('/'))) {
        const IconChoice themed = resolveStockIcon(app.icon, QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation));
        if (!themed.icon.isEmpty()) {
            app.icon = themed.icon;
            app.iconSize = themed.size;
        }
    }
    readScreenshots(c, app);
    app.developer = c.developer().name();
    app.license = c.projectLicense();
    app.isFree = c.isFloss();
    app.categories = c.categories();
    app.keywords = readKeywords(c);
    readReleases(c, app);
    for (const AppStream::ContentRating &r : c.contentRatings())
        app.minimumAge = qMax(app.minimumAge, int(r.minimumAge()));
    AppStream::Branding brand = c.branding();
    app.brandLight = brand.color(AppStream::Branding::ColorKind::Primary, AppStream::Branding::ColorSchemeKind::Light);
    app.brandDark = brand.color(AppStream::Branding::ColorKind::Primary, AppStream::Branding::ColorSchemeKind::Dark);
    app.homepage = c.url(AppStream::Component::UrlKindHomepage).toString();
    app.help = c.url(AppStream::Component::UrlKindHelp).toString();
    app.donate = c.url(AppStream::Component::UrlKindDonation).toString();
    app.bugtracker = c.url(AppStream::Component::UrlKindBugtracker).toString();
    app.desktopId = c.launchable(AppStream::Launchable::KindDesktopId).entries().value(0);
    app.noDisplay = launcherHidden(app.desktopId);
    const AppStream::Bundle flatpak = c.bundle(AppStream::Bundle::KindFlatpak);
    if (!flatpak.isEmpty()) {
        app.source = QStringLiteral("flatpak");
        app.ref = flatpak.id();
    } else if (!c.packageNames().isEmpty()) {
        app.source = QStringLiteral("apt");
        app.ref = c.packageNames().first();
    }
    return app;
}

QList<App> loadExtras()
{
    return parseExtras(readSmall(kShare + QStringLiteral("/extras.json")), userLanguage());
}

struct Loaded {
    QList<App> apps;
    Feeds feeds;
    QStringList windowsOrder;
    QByteArray bytes;  // the same, as the cache keeps it (until it is saved)
    QByteArray digest; // catalogDigest(bytes)
    QByteArray sources; // catalogSourcesFingerprint() it was read from, if known
    bool unchanged = false; // not read again: the sources are those of the list shown
};

QString windowsDataFile()
{
    const QString env = qEnvironmentVariable("RAYE_STORE_WINDOWS_DATA");
    return env.isEmpty() ? kShare + QStringLiteral("/windows-programs.json") : env;
}

// programs are installed by the Windows layer's runner: without it the
// Store only points at native versions and says which games can't run
bool canInstallWindowsPrograms()
{
    return qEnvironmentVariableIntValue("RAYE_STORE_WINDOWS") == 1
        || !QStandardPaths::findExecutable(QStringLiteral("raye-run-windows")).isEmpty();
}

// bump when App, Feeds or what fills them changes
constexpr int kCacheFormat = 6;

Loaded loadCached()
{
    Loaded out;
    QFile f(Catalog::cacheFile());
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QByteArray bytes = f.readAll();
    if (decodeCatalog(bytes, catalogCacheStamp(), out.apps, out.feeds, out.windowsOrder)) {
        out.digest = catalogDigest(bytes);
        out.sources = readSourcesNote(f.fileName(), out.digest);
    } else {
        out = Loaded();
    }
    return out;
}

void saveCache(const QByteArray &bytes, const QByteArray &digest, const QByteArray &sources)
{
    const QString path = Catalog::cacheFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit())
        saveSourcesNote(path, digest, sources);
}

Loaded loadEverything(const QByteArray &sources)
{
    AppStream::Pool pool;
    // AppStreamQt declares Flags but not the operators, so build it by hand
    AppStream::Pool::Flags flags(AppStream::Pool::FlagLoadOsCatalog);
    flags |= AppStream::Pool::FlagLoadFlatpak;
    pool.setFlags(flags);
    if (!pool.load())
        qWarning("raye-store: AppStream: %s", qPrintable(pool.lastError()));

    QHash<QString, App> byId;
    const auto box = pool.componentsByKind(AppStream::Component::KindDesktopApp);
    for (const AppStream::Component &c : box.toList()) {
        App app = fromComponent(c);
        if (app.ref.isEmpty())
            continue; // nothing to install it from
        const QString key = appKey(app.id);
        auto it = byId.find(key);
        if (it == byId.end()) {
            byId.insert(key, app);
        } else if (preferOver(app, *it)) {
            // the same app twice: one entry with both ways to install it
            mergeFormats(app, *it);
            *it = app;
        } else {
            mergeFormats(*it, app);
        }
    }
    // Raye's own entries: a .deb or an AppImage from the makers of an app
    // Flathub or the archive has too is one more way to install it
    for (const App &extra : loadExtras()) {
        auto it = byId.find(appKey(extra.id));
        if (it == byId.end())
            byId.insert(appKey(extra.id), extra);
        else {
            mergeFormats(*it, extra);
            it->recommended = it->recommended || extra.recommended;
            it->curated = it->curated || extra.curated;
            it->minimumAge = qMax(it->minimumAge, extra.minimumAge);
        }
    }
    const QString windowsData = windowsDataFile();
    const WindowsListing windows = readWindowsListing(readSmall(windowsData), QFileInfo(windowsData).absolutePath() + QStringLiteral("/icons"),
                                                      readWindowsTitles(windowsTitleDirs()), windowsProfileDir(),
                                                      userLanguage(), canInstallWindowsPrograms());
    for (const App &app : windows.apps) {
        if (!byId.contains(appKey(app.id)))
            byId.insert(appKey(app.id), app);
    }
    // apps that do the job of a Windows program are found by its name
    applyAlternatives(byId, parseAlternatives(readSmall(alternativesFile())));
    // the native version of a Windows program is found by its Windows name too
    for (auto it = windows.natives.cbegin(); it != windows.natives.cend(); ++it) {
        auto app = byId.find(it.key());
        if (app == byId.end())
            continue;
        app->windowsState = QStringLiteral("native");
        if (!app->keywords.contains(it.value(), Qt::CaseInsensitive))
            app->keywords.append(it.value());
    }

    Loaded out;
    out.windowsOrder = windows.order;
    // another cache can be named for development and tests
    out.feeds = loadFeeds(qEnvironmentVariable("RAYE_STORE_FEEDS", kFeeds));
    out.apps = byId.values();
    applyFeeds(out.apps, out.feeds, parseAptRank(readSmall(kShare + QStringLiteral("/apt-rank.tsv"))));
    const QSet<QString> allow = parseCurationAllow(readSmall(kShare + QStringLiteral("/curation.json")));
    const QSet<QString> retired = parseRetired(readSmall(kShare + QStringLiteral("/extras.json")));
    for (App &app : out.apps)
        app.listed = isListed(app, allow) && !retired.contains(appKey(app.id).toLower());
    hideArchiveTwins(out.apps);
    // listed with the words of the most complete entry, installed the best way
    for (App &app : out.apps)
        chooseFormat(app, {});
    // a stable base order; the rows sort themselves
    std::sort(out.apps.begin(), out.apps.end(), [](const App &a, const App &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    out.bytes = encodeCatalog(out.apps, out.feeds, out.windowsOrder, catalogCacheStamp());
    out.digest = catalogDigest(out.bytes);
    out.sources = sources;
    return out;
}

struct Walk {
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QSet<QPair<dev_t, ino_t>> folders; // a symlink back up must not loop
};

void addStat(Walk &w, char kind, const QString &path, const struct stat &st)
{
    w.hash.addData(QStringLiteral("%1 %2 %3 %4.%5 %6.%7 %8:%9\n")
                       .arg(QLatin1Char(kind)).arg(path).arg(qint64(st.st_size))
                       .arg(qint64(st.st_mtim.tv_sec)).arg(qint64(st.st_mtim.tv_nsec))
                       .arg(qint64(st.st_ctim.tv_sec)).arg(qint64(st.st_ctim.tv_nsec))
                       .arg(quint64(st.st_dev)).arg(quint64(st.st_ino))
                       .toUtf8());
}

void walk(Walk &w, const QString &path, bool icons, int depth)
{
    struct stat st;
    if (::stat(QFile::encodeName(path).constData(), &st) != 0) {
        w.hash.addData(QByteArray(QByteArray("- ") + path.toUtf8() + '\n'));
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (!icons)
            addStat(w, 'f', path, st);
        return;
    }
    if (depth > 12 || w.folders.contains({st.st_dev, st.st_ino}))
        return;
    w.folders.insert({st.st_dev, st.st_ino});
    // in an icons folder a file only matters by being there, which its
    // folder's times already say; thousands of icons stay unread
    if (icons)
        addStat(w, 'd', path, st);
    else
        w.hash.addData(QByteArray(QByteArray("d ") + path.toUtf8() + '\n'));
    const QDir::Filters filter = icons ? QDir::Dirs | QDir::NoDotAndDotDot : QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
    const QStringList names = QDir(path).entryList(filter, QDir::Name);
    for (const QString &name : names)
        walk(w, path + QLatin1Char('/') + name, icons || name == QLatin1String("icons"), depth + 1);
}

QString libraryOf(const void *symbol)
{
    Dl_info info;
    return dladdr(symbol, &info) && info.dli_fname ? QFile::decodeName(info.dli_fname) : QString();
}

struct InstalledNow {
    QSet<QString> refs;
    QList<SystemLauncher> launchers;
    SystemPart part;
};

// Where the stock launchers of the system live; /usr/local first.
const QStringList &launcherDirs()
{
    static const QStringList dirs{QStringLiteral("/usr/local/share/applications"), QStringLiteral("/usr/share/applications")};
    return dirs;
}

// The package of each launcher, by one dpkg-query over all their files.
QHash<QString, QString> launcherPackagesNow(const QList<SystemLauncher> &launchers)
{
    QHash<QString, QString> found;
    QStringList files;
    for (const SystemLauncher &l : launchers) {
        const QString local = launcherDirs().first() + QLatin1Char('/') + l.id + QLatin1String(".desktop");
        if (QFileInfo::exists(local))
            found.insert(l.id, QString()); // put there by hand: the person's
        else
            files.append(launcherDirs().last() + QLatin1Char('/') + l.id + QLatin1String(".desktop"));
    }
    if (files.isEmpty())
        return found;
    QProcess dpkg;
    dpkg.start(QStringLiteral("dpkg-query"), QStringList{QStringLiteral("-S")} + files);
    dpkg.waitForFinished(20000);
    found.insert(parseLauncherPackages(dpkg.readAllStandardOutput()));
    return found;
}

void readInstalledNow(InstalledNow &now)
{
    QSet<QString> &found = now.refs;
    QProcess flatpak;
    flatpak.start(QStringLiteral("flatpak"), {QStringLiteral("list"), QStringLiteral("--app"), QStringLiteral("--columns=ref")});
    flatpak.waitForFinished(20000);
    for (const QString &line : QString::fromUtf8(flatpak.readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        found.insert(QStringLiteral("app/") + line.trimmed());
    QProcess dpkg;
    dpkg.start(QStringLiteral("dpkg-query"),
               {QStringLiteral("-W"),
                QStringLiteral("-f=${Package}\\t${db:Status-Abbrev}\\t${Pre-Depends}\\t${Depends}\\t${Recommends}\\t${Provides}\\n")});
    dpkg.waitForFinished(20000);
    const QByteArray packages = dpkg.readAllStandardOutput();
    for (const QByteArray &line : packages.split('\n')) {
        const QList<QByteArray> parts = line.split('\t');
        if (parts.size() >= 2 && parts.at(1).startsWith("ii"))
            found.insert(QString::fromUtf8(parts.at(0)));
    }
    now.part.packages = rayesOwnPackages(packages);
    QFile identity(QStringLiteral("/usr/share/raye/app-identity/identity.json"));
    if (identity.open(QIODevice::ReadOnly))
        now.part.hiddenLaunchers = identityHiddenLaunchers(identity.readAll());
    now.part.launcherPackages = launcherPackagesNow(now.launchers);
    // AppImages the Store put in the person's folder (raye-store-appimage)
    const QDir images(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/raye-store/appimages"));
    for (const QString &file : images.entryList({QStringLiteral("*.AppImage")}, QDir::Files))
        found.insert(QStringLiteral("appimage:") + file.chopped(int(sizeof(".AppImage")) - 1));
    // Windows programs: a space with at least one program in it
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("raye-windows"));
    if (!tool.isEmpty()) {
        QProcess windows;
        windows.start(tool, {QStringLiteral("list"), QStringLiteral("--json")});
        windows.waitForFinished(20000);
        QHash<QString, QString> names;
        QFile data(windowsDataFile());
        if (data.open(QIODevice::ReadOnly)) {
            const auto programs = QJsonDocument::fromJson(data.readAll()).object().value(QStringLiteral("programs")).toArray();
            for (const QJsonValue &v : programs) {
                const auto program = v.toObject();
                names.insert(program.value(QStringLiteral("profile")).toString(),
                             program.value(QStringLiteral("name")).toString());
            }
        }
        for (const QJsonValue &v : QJsonDocument::fromJson(windows.readAllStandardOutput()).array()) {
            const auto program = v.toObject();
            const QString space = program.value(QStringLiteral("space")).toString();
            const QString ref = windowsRef(space);
            if (!isWindowsRef(ref))
                continue;
            // A plug-in left in a shared space does not keep its host installed.
            const QString catalogName = names.value(space);
            if (program.value(QStringLiteral("shared")).toBool() && !catalogName.isEmpty()) {
                const QString name = program.value(QStringLiteral("name")).toString();
                const QString suffix = name.mid(catalogName.size()).trimmed();
                if (!name.startsWith(catalogName, Qt::CaseInsensitive)
                    || (!suffix.isEmpty() && !suffix.front().isDigit()))
                    continue;
            }
            found.insert(ref);
        }
    }
}

QVariant dateOrNothing(qint64 secs)
{
    return secs > 0 ? QVariant(QDateTime::fromSecsSinceEpoch(secs, QTimeZone::UTC)) : QVariant();
}

} // namespace

QByteArray sourcesFingerprint(const QStringList &trees, const QStringList &folders, const QString &extra)
{
    Walk w;
    w.hash.addData(QByteArray(extra.toUtf8() + '\n'));
    for (const QString &tree : trees)
        walk(w, tree, tree.endsWith(QLatin1String("/icons")), 0);
    for (const QString &folder : folders) {
        struct stat st;
        if (::stat(QFile::encodeName(folder).constData(), &st) == 0)
            addStat(w, 'd', folder, st);
        else
            w.hash.addData(QByteArray(QByteArray("- ") + folder.toUtf8() + '\n'));
    }
    return w.hash.result();
}

QByteArray catalogSourcesFingerprint()
{
    const QString home = QDir::homePath();
    const QString flatpakSystem = qEnvironmentVariable("FLATPAK_SYSTEM_DIR", QStringLiteral("/var/lib/flatpak"));
    const QString flatpakUser = qEnvironmentVariable("FLATPAK_USER_DIR", home + QStringLiteral("/.local/share/flatpak"));
    QStringList trees{
        // AppStream's catalogs; /var/cache/*/cache is its own compiled
        // copy, rewritten by every read, so it stays out
        QStringLiteral("/usr/share/swcatalog"), QStringLiteral("/var/lib/swcatalog"),
        QStringLiteral("/var/cache/swcatalog/xml"), QStringLiteral("/var/cache/swcatalog/yaml"),
        QStringLiteral("/var/cache/swcatalog/icons"), QStringLiteral("/usr/share/app-info"),
        QStringLiteral("/var/lib/app-info"), QStringLiteral("/var/cache/app-info/xmls"),
        QStringLiteral("/var/cache/app-info/yaml"), QStringLiteral("/var/cache/app-info/icons"),
        QStringLiteral("/etc/appstream.conf"), QStringLiteral("/usr/share/appstream/appstream.conf"),
        QStringLiteral("/etc/os-release"), QStringLiteral("/usr/lib/os-release"),
        flatpakSystem + QStringLiteral("/appstream"), flatpakUser + QStringLiteral("/appstream"),
        QStringLiteral("/etc/flatpak/installations.d"),
        // the Store's own data
        kShare, qEnvironmentVariable("RAYE_STORE_FEEDS", kFeeds), windowsDataFile(),
        QFileInfo(windowsDataFile()).absolutePath() + QStringLiteral("/icons"), alternativesFile(), windowsProfileDir(),
        // this program and the library that reads AppStream
        QCoreApplication::applicationFilePath(), libraryOf(reinterpret_cast<const void *>(&as_pool_new)),
    };
    trees += windowsTitleDirs();
    for (const QString &conf : QDir(QStringLiteral("/etc/flatpak/installations.d")).entryList({QStringLiteral("*.conf")}, QDir::Files, QDir::Name)) {
        const QStringList lines = QString::fromUtf8(readSmall(QStringLiteral("/etc/flatpak/installations.d/") + conf)).split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.trimmed().startsWith(QLatin1String("Path=")))
                trees << line.trimmed().mid(5) + QStringLiteral("/appstream");
        }
    }
    // a launcher's NoDisplay hides an app, a theme icon can make one listed
    trees += QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    QStringList folders;
    for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        for (const char *size : {"128x128", "scalable", "256x256", "96x96", "64x64"})
            folders << dir + QStringLiteral("/icons/hicolor/") + QLatin1String(size) + QStringLiteral("/apps");
    }
    // what names and descriptions come out in, and where things are looked up
    QStringList extra{catalogCacheStamp(), QLocale().name()};
    const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QStringList keys = env.keys();
    keys.sort();
    for (const QString &key : std::as_const(keys)) {
        if (key.startsWith(QLatin1String("LC_")) || key.startsWith(QLatin1String("RAYE_")) || key.startsWith(QLatin1String("XDG_DATA"))
            || key == QLatin1String("LANG") || key == QLatin1String("LANGUAGE") || key == QLatin1String("HOME"))
            extra << key + QLatin1Char('=') + env.value(key);
    }
    return sourcesFingerprint(trees, folders, extra.join(QLatin1Char('\n')));
}

void saveSourcesNote(const QString &cacheFile, const QByteArray &digest, const QByteArray &sources)
{
    QSaveFile f(cacheFile + QStringLiteral(".sources"));
    if (sources.isEmpty() || !f.open(QIODevice::WriteOnly)) {
        QFile::remove(cacheFile + QStringLiteral(".sources"));
        return;
    }
    f.write(QByteArray(digest + sources));
    f.commit();
}

QByteArray readSourcesNote(const QString &cacheFile, const QByteArray &digest)
{
    QFile f(cacheFile + QStringLiteral(".sources"));
    if (!f.open(QIODevice::ReadOnly) || f.size() > 256)
        return {};
    const QByteArray note = f.readAll();
    // tied to these exact bytes: a note left by another list says nothing
    if (digest.isEmpty() || note.size() <= digest.size() || !note.startsWith(digest))
        return {};
    return note.mid(digest.size());
}

QString catalogCacheStamp()
{
    return QStringLiteral("%1/%2/%3").arg(kCacheFormat).arg(userLanguage())
        .arg(canInstallWindowsPrograms() ? 1 : 0);
}

static QDataStream &operator<<(QDataStream &s, const Screenshot &v) { return s << v.thumb << v.full << v.caption; }
static QDataStream &operator>>(QDataStream &s, Screenshot &v) { return s >> v.thumb >> v.full >> v.caption; }
static QDataStream &operator<<(QDataStream &s, const Release &v) { return s << v.version << v.date << v.notes; }
static QDataStream &operator>>(QDataStream &s, Release &v) { return s >> v.version >> v.date >> v.notes; }
static QDataStream &operator<<(QDataStream &s, const FeedEntry &v)
{
    return s << v.installs << v.trending << v.verified << v.updatedAt << v.addedAt;
}
static QDataStream &operator>>(QDataStream &s, FeedEntry &v)
{
    return s >> v.installs >> v.trending >> v.verified >> v.updatedAt >> v.addedAt;
}
static QDataStream &operator<<(QDataStream &s, const AppFormat &v) { return s << v.source << v.ref << v.desktopId; }
static QDataStream &operator>>(QDataStream &s, AppFormat &v) { return s >> v.source >> v.ref >> v.desktopId; }
static QDataStream &operator<<(QDataStream &s, const Rating &v) { return s << v.average << v.count << v.histogram; }
static QDataStream &operator>>(QDataStream &s, Rating &v) { return s >> v.average >> v.count >> v.histogram; }

// one function for both ways, so the two can never list fields differently
template<typename Stream, typename A>
static Stream &appFields(Stream &s, A &a)
{
    s % a.id % a.name % a.summary % a.description % a.icon % a.iconSize % a.screenshot % a.screenshots % a.videos
      % a.developer % a.license % a.source % a.ref % a.categories % a.keywords % a.releases % a.minimumAge
      % a.brandLight % a.brandDark % a.homepage % a.help % a.donate % a.bugtracker % a.licenseUrl % a.desktopId % a.isFree
      % a.preview % a.noDisplay % a.windowsState % a.windowsNote % a.windowsAntiCheat % a.downloadSize % a.downloadPage
      % a.verified % a.popularity % a.trending % a.updatedAt % a.addedAt % a.ratingAvg % a.ratingCount
      % a.ratingHistogram % a.listed % a.replaces % a.formats % a.recommended;
    return s;
}

namespace {
struct Writer {
    QDataStream &s;
    template<typename T>
    Writer &operator%(const T &v) { s << v; return *this; }
};
struct Reader {
    QDataStream &s;
    template<typename T>
    Reader &operator%(T &v) { s >> v; return *this; }
};
const quint32 kCacheMagic = 0x52435354; // "RCST"
} // namespace

QByteArray encodeCatalog(const QList<App> &apps, const Feeds &feeds, const QStringList &windowsOrder, const QString &stamp)
{
    QByteArray bytes;
    QDataStream s(&bytes, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s << kCacheMagic << stamp << qint32(apps.size());
    Writer w{s};
    for (const App &a : apps)
        appFields(w, a);
    // sorted: a QHash comes out in a different order in every process, and
    // equal lists must give equal bytes
    auto sorted = [](const auto &hash) {
        QMap<QString, typename std::decay_t<decltype(hash)>::mapped_type> map;
        for (auto it = hash.cbegin(); it != hash.cend(); ++it)
            map.insert(it.key(), it.value());
        return map;
    };
    s << sorted(feeds.apps) << sorted(feeds.lists) << sorted(feeds.ratings) << feeds.pickOfTheDay << feeds.picksOfTheWeek
      << windowsOrder;
    return bytes;
}

QByteArray catalogDigest(const QByteArray &bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

bool decodeCatalog(const QByteArray &bytes, const QString &stamp, QList<App> &apps, Feeds &feeds, QStringList &windowsOrder)
{
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    QString theirs;
    qint32 count = -1;
    s >> magic >> theirs >> count;
    if (magic != kCacheMagic || theirs != stamp || count < 0 || s.status() != QDataStream::Ok)
        return false;
    QList<App> list;
    list.reserve(qMin(count, 100000));
    Reader r{s};
    for (qint32 i = 0; i < count && s.status() == QDataStream::Ok; ++i) {
        App a;
        appFields(r, a);
        list.append(std::move(a));
    }
    QMap<QString, FeedEntry> feedApps;
    QMap<QString, QStringList> lists;
    QMap<QString, Rating> ratings;
    Feeds f;
    QStringList order;
    s >> feedApps >> lists >> ratings >> f.pickOfTheDay >> f.picksOfTheWeek >> order;
    f.apps = QHash<QString, FeedEntry>(feedApps.cbegin(), feedApps.cend());
    f.lists = QHash<QString, QStringList>(lists.cbegin(), lists.cend());
    f.ratings = QHash<QString, Rating>(ratings.cbegin(), ratings.cend());
    if (s.status() != QDataStream::Ok || !s.atEnd())
        return false;
    apps = std::move(list);
    feeds = std::move(f);
    windowsOrder = std::move(order);
    return true;
}

QString App::kind() const
{
    return appKind(categories);
}

QString appKey(const QString &id)
{
    return id.endsWith(QLatin1String(".desktop")) ? id.chopped(8) : id;
}

QString appKind(const QStringList &categories)
{
    return categories.contains(QLatin1String("Game")) ? QStringLiteral("game") : QStringLiteral("app");
}

QList<App> parseExtras(const QByteArray &json, const QString &lang)
{
    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    QList<App> apps;
    const QJsonArray list = QJsonDocument::fromJson(json).object().value(QStringLiteral("apps")).toArray();
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        const QString url = o.value(QStringLiteral("url")).toString();
        const QString pkg = o.value(QStringLiteral("package")).toString();
        const bool deb = url.startsWith(QLatin1String("https://")) && sha256.match(o.value(QStringLiteral("sha256")).toString()).hasMatch()
            && isPackageName(pkg);
        // the makers' AppImage: {"url": "https://...", "sha256": "..."}
        const QJsonObject imageJson = o.value(QStringLiteral("appimage")).toObject();
        const bool appImage = imageJson.value(QStringLiteral("url")).toString().startsWith(QLatin1String("https://"))
            && sha256.match(imageJson.value(QStringLiteral("sha256")).toString()).hasMatch();
        // a package of Raye's own APT repo (Raye Community): apt installs it
        const QString repo = o.value(QStringLiteral("apt")).toString();
        const bool fromRepo = !deb && isPackageName(repo);
        // an app its makers publish in their own Flatpak repository
        const QString bundle = o.value(QStringLiteral("flatpak")).toString();
        const bool fromRemote = !deb && !fromRepo && bundle.startsWith(QLatin1String("app/"));
        if (!deb && !appImage && !fromRepo && !fromRemote)
            continue;
        App app;
        app.id = o.value(QStringLiteral("id")).toString();
        app.name = o.value(QStringLiteral("name")).toString();
        app.summary = localized(o.value(QStringLiteral("summary")), lang);
        app.description = localized(o.value(QStringLiteral("description")), lang);
        app.icon = o.value(QStringLiteral("icon")).toString();
        // an app only Raye lists (no Flathub twin) is judged on its icon too
        if (app.icon.startsWith(QLatin1Char('/')))
            app.iconSize = qMax(0, QImageReader(app.icon).size().width());
        const QString homepage = o.value(QStringLiteral("homepage")).toString();
        if (homepage.startsWith(QLatin1String("https://")))
            app.homepage = homepage;
        for (const QJsonValue &k : o.value(QStringLiteral("keywords")).toArray())
            app.keywords.append(k.toString());
        // the launcher the package installs, when it is not named after the id
        static const QRegularExpression desktopFile(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*\\.desktop$"));
        const QString desktop = o.value(QStringLiteral("desktop")).toString();
        if (desktopFile.match(desktop).hasMatch())
            app.desktopId = desktop;
        app.developer = o.value(QStringLiteral("developer")).toString();
        app.license = o.value(QStringLiteral("license")).toString();
        for (const QJsonValue &c : o.value(QStringLiteral("categories")).toArray())
            app.categories.append(c.toString());
        app.preview = o.value(QStringLiteral("preview")).toBool();
        app.recommended = o.value(QStringLiteral("featured")).toBool();
        app.minimumAge = o.value(QStringLiteral("minimumAge")).toInt(-1);
        if (app.id.isEmpty() || app.name.isEmpty())
            continue;
        App image = app;
        image.source = QStringLiteral("appimage");
        image.ref = QStringLiteral("appimage:") + appKey(app.id);
        // the launcher raye-store-appimage writes for it
        image.desktopId = QStringLiteral("raye-appimage-") + appKey(app.id) + QStringLiteral(".desktop");
        if (deb) {
            app.source = QStringLiteral("raye");
            app.ref = pkg;
            if (appImage)
                mergeFormats(app, image);
            apps.append(app);
        } else if (fromRepo) {
            app.source = QStringLiteral("apt");
            app.ref = repo;
            app.curated = true;
            apps.append(app);
        } else if (fromRemote) {
            app.source = QStringLiteral("flatpak");
            app.ref = bundle;
            app.curated = true;
            apps.append(app);
        } else {
            apps.append(image);
        }
    }
    return apps;
}

QStringList parseFeatured(const QByteArray &json)
{
    QStringList ids;
    const QSet<QString> valid = [&json] {
        QSet<QString> out;
        for (const App &app : parseExtras(json))
            out.insert(app.id);
        return out;
    }();
    const QJsonArray list = QJsonDocument::fromJson(json).object().value(QStringLiteral("apps")).toArray();
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        const QString id = o.value(QStringLiteral("id")).toString();
        if (o.value(QStringLiteral("featured")).toBool() && valid.contains(id))
            ids.append(id);
    }
    return ids;
}

bool preferOver(const App &candidate, const App &current)
{
    return candidate.source == QLatin1String("flatpak") && current.source != QLatin1String("flatpak");
}

int formatRank(const QString &source)
{
    static const QStringList order{QStringLiteral("apt"), QStringLiteral("raye"), QStringLiteral("flatpak"),
                                   QStringLiteral("appimage")};
    const int rank = int(order.indexOf(source));
    return rank < 0 ? int(order.size()) : rank;
}

namespace {
QList<AppFormat> formatsOf(const App &app)
{
    if (!app.formats.isEmpty())
        return app.formats;
    if (app.ref.isEmpty())
        return {};
    return {AppFormat{app.source, app.ref, app.desktopId}};
}
} // namespace

void mergeFormats(App &into, const App &other)
{
    QList<AppFormat> all = formatsOf(into);
    for (const AppFormat &f : formatsOf(other)) {
        const bool known = std::any_of(all.cbegin(), all.cend(), [&f](const AppFormat &g) { return g.source == f.source; });
        if (!known)
            all.append(f);
    }
    std::stable_sort(all.begin(), all.end(), [](const AppFormat &a, const AppFormat &b) {
        return formatRank(a.source) < formatRank(b.source);
    });
    into.formats = all.size() > 1 ? all : QList<AppFormat>();
    // what the page shows: filled in from the other where this one has nothing
    if (into.desktopId.isEmpty())
        into.desktopId = other.desktopId;
    if (into.homepage.isEmpty())
        into.homepage = other.homepage;
    if (into.screenshots.isEmpty() && into.screenshot.isEmpty()) {
        into.screenshots = other.screenshots;
        into.screenshot = other.screenshot;
    }
}

bool chooseFormat(App &app, const QSet<QString> &installed)
{
    if (app.formats.size() < 2)
        return false;
    const AppFormat *pick = &app.formats.first();
    for (const AppFormat &f : std::as_const(app.formats)) {
        if (installed.contains(f.ref)) {
            pick = &f;
            break;
        }
    }
    if (app.source == pick->source && app.ref == pick->ref && app.desktopId == pick->desktopId)
        return false;
    app.source = pick->source;
    app.ref = pick->ref;
    app.desktopId = pick->desktopId;
    return true;
}

IconChoice pickIcon(const QList<IconCandidate> &candidates)
{
    const IconCandidate *best = nullptr;
    // lower is better: 0 disk >= 128, 1 disk >= 64, 2 remote, 3 disk smaller, 4 theme name
    int bestTier = 5;
    auto tierOf = [](const IconCandidate &c) {
        if (c.url.isEmpty())
            return 5;
        switch (c.kind) {
        case IconCandidate::Cached:
        case IconCandidate::Local:
            return c.width >= 128 ? 0 : c.width >= kMinIcon ? 1 : 3;
        case IconCandidate::Remote:
            return 2;
        case IconCandidate::Stock:
            return 4;
        }
        return 5;
    };
    for (const IconCandidate &c : candidates) {
        const int tier = tierOf(c);
        if (tier == 5)
            continue;
        bool better = tier < bestTier;
        if (!better && tier == bestTier && best) {
            // the closest to 128 among the big ones, else the biggest
            better = tier == 0 ? c.width < best->width : c.width > best->width;
        }
        if (better) {
            best = &c;
            bestTier = tier;
        }
    }
    if (!best)
        return {};
    return {best->url, best->kind == IconCandidate::Stock ? 0 : best->width};
}

IconChoice resolveStockIcon(const QString &name, const QStringList &dataDirs)
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._+-]*$"));
    if (!plain.match(name).hasMatch())
        return {};
    static const QList<QPair<QString, int>> sizes{{QStringLiteral("128x128"), 128}, {QStringLiteral("scalable"), 128},
                                                  {QStringLiteral("256x256"), 256}, {QStringLiteral("96x96"), 96},
                                                  {QStringLiteral("64x64"), 64}};
    for (const QString &dir : dataDirs) {
        for (const auto &[folder, size] : sizes) {
            for (const char *ext : {".png", ".svg"}) {
                const QString path = dir + QStringLiteral("/icons/hicolor/") + folder + QStringLiteral("/apps/") + name + QLatin1String(ext);
                if (QFileInfo(path).isFile())
                    return {path, size};
            }
        }
    }
    return {};
}

QList<SystemLauncher> readSystemLaunchers(const QStringList &dirs)
{
    QList<SystemLauncher> out;
    QSet<QString> seen;
    for (const QString &dir : dirs) {
        const QFileInfoList files = QDir(dir).entryInfoList({QStringLiteral("*.desktop")}, QDir::Files | QDir::Readable);
        for (const QFileInfo &file : files) {
            const QString id = file.completeBaseName();
            if (seen.contains(id))
                continue;
            seen.insert(id);
            const QByteArray contents = readSmall(file.filePath());
            if (desktopEntryHidden(contents))
                continue;
            static const QRegularExpression nameLine(QStringLiteral("^Name=(.*)$"), QRegularExpression::MultilineOption);
            const QString name = nameLine.match(QString::fromUtf8(contents)).captured(1).trimmed();
            if (!name.isEmpty())
                out.append({id, name});
        }
    }
    return out;
}

QString systemLauncherFor(const App &app, const QList<SystemLauncher> &launchers)
{
    const QString desktop = appKey(app.desktopId);
    const QString key = appKey(app.id);
    for (const SystemLauncher &l : launchers) {
        if (l.id == desktop || l.id == key)
            return l.id + QLatin1String(".desktop");
    }
    // org.mozilla.firefox is firefox, org.libreoffice.LibreOffice is
    // libreoffice-startcenter, when the names agree as well
    const QString word = key.section(QLatin1Char('.'), -1).toLower();
    const QString name = foldText(app.name);
    if (word.isEmpty() || name.isEmpty())
        return {};
    const auto sameName = [&name](const QString &other) {
        const QString folded = foldText(other);
        return folded == name || folded.startsWith(name + QLatin1Char(' ')) || name.startsWith(folded + QLatin1Char(' '));
    };
    for (const SystemLauncher &l : launchers) {
        const QString id = l.id.toLower();
        if ((id == word || id.startsWith(word + QLatin1Char('-'))) && sameName(l.name))
            return l.id + QLatin1String(".desktop");
    }
    return {};
}

QStringList currentDesktops()
{
    const QString env = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    const QStringList desktops = env.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    return desktops.isEmpty() ? QStringList{QStringLiteral("KDE")} : desktops;
}

bool coversTheDesktop(const QString &appId, const QStringList &desktops)
{
    // a live wallpaper that is an ordinary window on KDE
    return appId == QLatin1String("io.github.jeffshee.Hidamari") && desktops.contains(QLatin1String("KDE"));
}

bool desktopEntryHidden(const QByteArray &contents, const QStringList &desktops)
{
    const auto names = [](const QByteArray &value) {
        return QString::fromUtf8(value).split(QLatin1Char(';'), Qt::SkipEmptyParts);
    };
    const auto meets = [&desktops](const QStringList &list) {
        return std::any_of(desktops.cbegin(), desktops.cend(), [&list](const QString &d) { return list.contains(d); });
    };
    bool inEntry = false;
    for (const QByteArray &raw : contents.split('\n')) {
        const QByteArray line = raw.trimmed();
        if (line.startsWith('[')) {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inEntry)
            continue;
        const qsizetype eq = line.indexOf('=');
        if (eq < 0)
            continue;
        const QByteArray key = line.left(eq).trimmed();
        const QByteArray value = line.mid(eq + 1).trimmed();
        if ((key == "NoDisplay" || key == "Hidden" || key == "Terminal") && value == "true")
            return true;
        if (key == "OnlyShowIn" && !meets(names(value)))
            return true;
        if (key == "NotShowIn" && meets(names(value)))
            return true;
    }
    return false;
}

QSet<QString> rayesOwnPackages(const QByteArray &dpkgLines)
{
    // package -> what it needs, each need a list of alternatives
    QHash<QString, QList<QStringList>> needs;
    QHash<QString, QStringList> providers;
    const auto relations = [](const QByteArray &field) {
        QList<QStringList> out;
        for (const QByteArray &need : field.split(',')) {
            QStringList alternatives;
            for (const QByteArray &alt : need.split('|')) {
                QString name = QString::fromUtf8(alt).trimmed().section(QLatin1Char(' '), 0, 0).section(QLatin1Char(':'), 0, 0);
                if (!name.isEmpty())
                    alternatives.append(name);
            }
            if (!alternatives.isEmpty())
                out.append(alternatives);
        }
        return out;
    };
    for (const QByteArray &line : dpkgLines.split('\n')) {
        const QList<QByteArray> parts = line.split('\t');
        if (parts.size() < 2 || !parts.at(1).startsWith("ii"))
            continue;
        const QString name = QString::fromUtf8(parts.at(0)).trimmed().section(QLatin1Char(':'), 0, 0);
        QList<QStringList> list;
        for (int i = 2; i < qMin<qsizetype>(parts.size(), 5); ++i)
            list += relations(parts.at(i));
        needs.insert(name, list);
        if (parts.size() > 5) {
            for (const QStringList &virt : relations(parts.at(5)))
                providers[virt.first()].append(name);
        }
    }
    QSet<QString> own;
    QStringList todo;
    for (auto it = needs.cbegin(); it != needs.cend(); ++it) {
        if (it.key().startsWith(QLatin1String("raye-")))
            todo.append(it.key());
    }
    while (!todo.isEmpty()) {
        const QString name = todo.takeLast();
        if (own.contains(name))
            continue;
        own.insert(name);
        for (const QStringList &alternatives : needs.value(name)) {
            for (const QString &alt : alternatives) {
                if (needs.contains(alt))
                    todo.append(alt);
                for (const QString &p : providers.value(alt))
                    todo.append(p);
            }
        }
    }
    return own;
}

QSet<QString> identityHiddenLaunchers(const QByteArray &json)
{
    QSet<QString> out;
    const QJsonObject apps = QJsonDocument::fromJson(json).object().value(QStringLiteral("apps")).toObject();
    for (auto it = apps.begin(); it != apps.end(); ++it) {
        const QJsonObject app = it.value().toObject();
        if (app.value(QStringLiteral("hidden")).toBool() || !app.value(QStringLiteral("replaced_by")).toString().isEmpty())
            out.insert(it.key());
    }
    return out;
}

QHash<QString, QString> parseLauncherPackages(const QByteArray &output)
{
    QHash<QString, QString> out;
    for (const QByteArray &raw : output.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.startsWith(QLatin1String("diversion ")))
            continue;
        const qsizetype colon = line.indexOf(QLatin1String(": /"));
        if (colon <= 0)
            continue;
        const QString package = line.left(colon).section(QLatin1Char(','), 0, 0).trimmed().section(QLatin1Char(':'), 0, 0);
        const QString file = line.mid(colon + 2);
        if (!file.endsWith(QLatin1String(".desktop")))
            continue;
        out.insert(appKey(file.section(QLatin1Char('/'), -1)), package);
    }
    return out;
}

bool neverInLibrary(const QString &package)
{
    // the system's own tools: the Store, Raye Update and Raye Settings do
    // their work, and a person never installs them to use as an app
    static const QSet<QString> never{
        QStringLiteral("synaptic"), QStringLiteral("aptitude"), QStringLiteral("plasma-discover"),
        QStringLiteral("gnome-software"), QStringLiteral("software-properties-qt"),
        QStringLiteral("software-properties-kde"), QStringLiteral("software-properties-gtk"),
        QStringLiteral("update-manager"), QStringLiteral("systemsettings"), QStringLiteral("kwalletmanager"),
        QStringLiteral("kinfocenter"), QStringLiteral("kmenuedit"), QStringLiteral("khelpcenter"),
    };
    return package.startsWith(QLatin1String("raye-")) || never.contains(package);
}

Rating parseRating(const QJsonObject &stars)
{
    Rating r;
    qint64 sum = 0;
    for (int k = 1; k <= 5; ++k) {
        const QJsonValue v = stars.value(QStringLiteral("star%1").arg(k));
        const double n = v.isDouble() ? v.toDouble() : 0;
        const int count = n > 0 && n < 1e9 ? int(n) : 0;
        r.histogram[k - 1] = count;
        r.count += count;
        sum += qint64(k) * count;
    }
    if (r.count > 0)
        r.average = double(sum) / r.count;
    return r;
}

Feeds loadFeeds(const QString &dir)
{
    Feeds feeds;
    for (const char *name : {"popular", "trending", "recently-updated", "recently-added"}) {
        const QJsonDocument doc = QJsonDocument::fromJson(readSmall(dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".json")));
        if (!doc.isArray())
            continue;
        QStringList &order = feeds.lists[QLatin1String(name)];
        for (const QJsonValue &v : doc.array()) {
            const QJsonObject o = v.toObject();
            const QString id = o.value(QStringLiteral("id")).toString();
            if (id.isEmpty())
                continue;
            const QString key = appKey(id);
            FeedEntry &e = feeds.apps[key];
            const double installs = o.value(QStringLiteral("installs_last_month")).toDouble();
            if (installs > 0 && installs < 1e12)
                e.installs = qMax(e.installs, qint64(installs));
            // can be below zero (falling); the highest of the lists wins
            const QJsonValue trending = o.value(QStringLiteral("trending"));
            if (trending.isDouble() && (e.trending == 0 || trending.toDouble() > e.trending))
                e.trending = trending.toDouble();
            e.verified = e.verified || o.value(QStringLiteral("verified")).toBool();
            e.updatedAt = qMax(e.updatedAt, parseTime(o.value(QStringLiteral("updated_at"))));
            e.addedAt = qMax(e.addedAt, parseTime(o.value(QStringLiteral("added_at"))));
            if (!order.contains(key))
                order.append(key);
        }
    }
    const QJsonObject picks = QJsonDocument::fromJson(readSmall(dir + QStringLiteral("/picks.json"))).object();
    feeds.pickOfTheDay = appKey(picks.value(QStringLiteral("day")).toString());
    for (const QJsonValue &v : picks.value(QStringLiteral("week")).toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            feeds.picksOfTheWeek.append(appKey(v.toString()));
    }
    const QJsonObject ratings = QJsonDocument::fromJson(readSmall(dir + QStringLiteral("/ratings.json"))).object();
    for (auto it = ratings.constBegin(); it != ratings.constEnd(); ++it) {
        if (it.value().isObject())
            feeds.ratings.insert(appKey(it.key()), parseRating(it.value().toObject()));
    }
    return feeds;
}

QHash<QString, qint64> parseAptRank(const QByteArray &tsv)
{
    QHash<QString, qint64> rank;
    for (const QByteArray &raw : tsv.split('\n')) {
        const QByteArray line = raw.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const QList<QByteArray> fields = line.split('\t');
        if (fields.size() != 2)
            continue;
        const QString name = QString::fromUtf8(fields.at(0));
        bool ok = false;
        const qint64 count = fields.at(1).toLongLong(&ok);
        if (ok && count > 0 && isPackageName(name))
            rank.insert(name, count);
    }
    return rank;
}

QSet<QString> parseCurationAllow(const QByteArray &json)
{
    QSet<QString> allow;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).object().value(QStringLiteral("allow")).toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            allow.insert(appKey(v.toString()));
    }
    return allow;
}

QString flatpakRemote(const QString &ref, const QByteArray &extrasJson)
{
    const QJsonArray list = QJsonDocument::fromJson(extrasJson).object().value(QStringLiteral("apps")).toArray();
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        const QString remote = o.value(QStringLiteral("remote")).toString();
        if (!remote.isEmpty() && o.value(QStringLiteral("flatpak")).toString() == ref)
            return remote;
    }
    return QStringLiteral("flathub");
}

QString installRemote(const QString &ref)
{
    return flatpakRemote(ref, readSmall(kShare + QStringLiteral("/extras.json")));
}

QSet<QString> parseRetired(const QByteArray &json)
{
    QSet<QString> retired;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).object().value(QStringLiteral("retired")).toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            retired.insert(appKey(v.toString()).toLower());
    }
    return retired;
}

void applyFeeds(QList<App> &apps, const Feeds &feeds, const QHash<QString, qint64> &aptRank)
{
    qint64 flathubTop = 0, aptTop = 0;
    for (const FeedEntry &e : feeds.apps)
        flathubTop = qMax(flathubTop, e.installs);
    for (qint64 n : aptRank)
        aptTop = qMax(aptTop, n);
    for (App &app : apps) {
        const QString key = appKey(app.id);
        const bool onFlathub = app.source == QLatin1String("flatpak")
            || std::any_of(app.formats.cbegin(), app.formats.cend(), [](const AppFormat &f) { return f.source == QLatin1String("flatpak"); });
        if (onFlathub) {
            const auto it = feeds.apps.constFind(key);
            if (it != feeds.apps.constEnd()) {
                app.popularity = it->installs;
                app.trending = it->trending;
                app.verified = it->verified;
                app.updatedAt = qMax(app.updatedAt, it->updatedAt);
                if (it->addedAt > 0)
                    app.addedAt = it->addedAt;
            }
        } else if (app.source == QLatin1String("apt")) {
            const qint64 n = aptRank.value(app.ref);
            app.popularity = flathubTop > 0 && aptTop > 0 ? n * flathubTop / aptTop : n;
        }
        const auto r = feeds.ratings.constFind(key);
        if (r != feeds.ratings.constEnd()) {
            app.ratingAvg = r->average;
            app.ratingCount = r->count;
            app.ratingHistogram = r->histogram;
        }
    }
}

bool isListed(const App &app, const QSet<QString> &allow)
{
    // a game that can't run here has nothing to install, and is listed
    if (app.source == QLatin1String("windows") && app.windowsState == QLatin1String("blocked"))
        return !app.name.isEmpty() && !app.summary.isEmpty();
    if (app.name.isEmpty() || app.summary.isEmpty() || app.ref.isEmpty() || app.noDisplay || app.icon.isEmpty())
        return false;
    if (app.source == QLatin1String("raye") || app.source == QLatin1String("windows") || app.recommended || app.curated)
        return true; // curated by hand
    const bool remote = app.icon.startsWith(QLatin1String("https://")) || app.icon.startsWith(QLatin1String("http://"));
    // remote icons come at 128 px when AppStream does not say
    if (remote ? (app.iconSize != 0 && app.iconSize < kMinIcon) : app.iconSize < kMinIcon)
        return false;
    if (app.source == QLatin1String("apt"))
        return !app.screenshots.isEmpty() || !app.screenshot.isEmpty() || allow.contains(appKey(app.id));
    return true;
}

void hideArchiveTwins(QList<App> &apps)
{
    QSet<QString> flathub;
    for (const App &app : std::as_const(apps)) {
        if (app.listed && app.source == QLatin1String("flatpak"))
            flathub.insert(foldText(app.name).simplified());
    }
    for (App &app : apps) {
        if (app.listed && app.source == QLatin1String("apt") && flathub.contains(foldText(app.name).simplified()))
            app.listed = false;
    }
}

QString foldText(const QString &text)
{
    const QString decomposed = text.normalized(QString::NormalizationForm_KD).toCaseFolded();
    QString out;
    out.reserve(decomposed.size());
    for (const QChar ch : decomposed) {
        switch (ch.category()) {
        case QChar::Mark_NonSpacing:
        case QChar::Mark_SpacingCombining:
        case QChar::Mark_Enclosing:
            continue;
        default:
            break;
        }
        switch (ch.unicode()) {
        case 0x00df: out += QLatin1String("ss"); break; // ß
        case 0x00e6: out += QLatin1String("ae"); break; // æ
        case 0x0153: out += QLatin1String("oe"); break; // œ
        case 0x00f8: out += QLatin1Char('o'); break;    // ø
        case 0x0111: out += QLatin1Char('d'); break;    // đ
        case 0x0142: out += QLatin1Char('l'); break;    // ł
        case 0x0131: out += QLatin1Char('i'); break;    // dotless i
        default: out += ch;
        }
    }
    return out;
}

int searchScore(const QString &query, const App &app)
{
    const QString q = foldText(query).simplified();
    if (q.isEmpty())
        return 0;
    const QString name = foldText(app.name).simplified();
    if (name == q)
        return 100;
    if (name.startsWith(q))
        return 80;
    const QStringList nameWords = words(name);
    for (qsizetype i = 1; i < nameWords.size(); ++i) {
        if (nameWords.mid(i).join(QLatin1Char(' ')).startsWith(q))
            return 60;
    }
    const QStringList queryWords = words(q);
    if (queryWords.size() >= 2 && nameWords.size() >= 2 && wordsMatch(queryWords, nameWords, false))
        return 58;
    if (nameWords.size() >= 2 && queryWords.size() == 1 && q.size() >= 2 && initialsOf(nameWords).startsWith(q))
        return 55;
    const bool fuzzy = q.size() >= 5;
    if (fuzzy) {
        if (queryWords.size() >= 2 && nameWords.size() >= 2 && wordsMatch(queryWords, nameWords, true))
            return 50;
        if (nearMiss(q, name))
            return 50;
        for (const QString &w : nameWords) {
            if (nearMiss(q, w))
                return 50;
        }
    }
    // the exact name of a Windows program this app stands in for: it is
    // the answer, ahead of names that only start the same way
    if (!app.replaces.isEmpty()) {
        for (const QString &k : app.keywords) {
            if (foldText(k).simplified() == q)
                return 90;
        }
    }
    int best = 0;
    for (const QString &k : app.keywords) {
        const QString kw = foldText(k).simplified();
        if (kw.isEmpty())
            continue;
        if (kw.startsWith(q))
            return 40;
        if (fuzzy && withinOneEdit(q, kw))
            best = 35;
    }
    if (best)
        return best;
    const QStringList summaryWords = words(foldText(app.summary));
    if (queryWords.isEmpty())
        return 0;
    for (const QString &qw : queryWords) {
        if (std::none_of(summaryWords.cbegin(), summaryWords.cend(), [&qw](const QString &sw) { return sw.startsWith(qw); }))
            return 0;
    }
    return 20;
}

Catalog::Catalog(QObject *parent)
    : QAbstractListModel(parent)
{
}

QString Catalog::cacheFile()
{
    const QString env = qEnvironmentVariable("RAYE_STORE_CACHE");
    if (!env.isEmpty())
        return env;
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/raye-store/catalog");
}

void Catalog::reload()
{
    if (m_busy) {
        // the fresh metadata came while the old was still being read
        m_again = true;
        return;
    }
    m_busy = true;
    if (m_settled) {
        m_settled = false;
        Q_EMIT settledChanged();
    }
    const bool nothingShown = m_shown.isEmpty() && m_apps.isEmpty();
    if (nothingShown && !m_loading) {
        m_loading = true;
        Q_EMIT loadingChanged();
    }
    // the GUI thread only swaps lists: reading, parsing and comparing all
    // happen on a worker, so the window keeps resizing and painting
    auto show = [this](Loaded loaded) {
        m_shownSources = std::move(loaded.sources);
        if (!loaded.digest.isEmpty() && loaded.digest == m_shown)
            return; // the same list again: no reset, no rebuilt rows
        m_windowsOrder = std::move(loaded.windowsOrder);
        setFeeds(std::move(loaded.feeds));
        setApps(std::move(loaded.apps));
        m_shown = std::move(loaded.digest);
        refreshInstalled();
        if (m_loading) {
            m_loading = false;
            Q_EMIT loadingChanged();
        }
    };
    auto full = [this, show] {
        auto *watcher = new QFutureWatcher<Loaded>(this);
        connect(watcher, &QFutureWatcher<Loaded>::finished, this, [this, watcher, show] {
            Loaded loaded = watcher->result();
            if (!loaded.unchanged)
                show(std::move(loaded));
            watcher->deleteLater();
            m_busy = false;
            m_settled = true;
            Q_EMIT settledChanged();
            if (std::exchange(m_again, false))
                reload();
        });
        // reading AppStream costs a few seconds and a few hundred MB: not
        // when every file it reads is the one the list shown came from
        watcher->setFuture(QtConcurrent::run([shownSources = m_shownSources] {
            const QByteArray sources = catalogSourcesFingerprint();
            if (!shownSources.isEmpty() && sources == shownSources) {
                Loaded same;
                same.unchanged = true;
                return same;
            }
            Loaded loaded = loadEverything(sources);
            saveCache(loaded.bytes, loaded.digest, loaded.sources);
            loaded.bytes.clear();
            return loaded;
        }));
    };
    if (!nothingShown) {
        full();
        return;
    }
    // last run's list first, read in a few milliseconds, then the real one
    auto *cached = new QFutureWatcher<Loaded>(this);
    connect(cached, &QFutureWatcher<Loaded>::finished, this, [cached, show, full] {
        Loaded loaded = cached->result();
        if (!loaded.digest.isEmpty())
            show(std::move(loaded));
        cached->deleteLater();
        full();
    });
    cached->setFuture(QtConcurrent::run(loadCached));
}

void Catalog::refreshInstalled()
{
    // flatpak, dpkg-query and raye-windows are three processes: never on
    // the GUI thread
    if (m_installedBusy) {
        m_installedAgain = true;
        return;
    }
    m_installedBusy = true;
    auto *watcher = new QFutureWatcher<InstalledNow>(this);
    connect(watcher, &QFutureWatcher<InstalledNow>::finished, this, [this, watcher] {
        InstalledNow now = watcher->result();
        watcher->deleteLater();
        m_launchers = std::move(now.launchers);
        m_systemPart = std::move(now.part);
        setInstalled(std::move(now.refs), true);
        m_installedBusy = false;
        if (std::exchange(m_installedAgain, false))
            refreshInstalled();
    });
    watcher->setFuture(QtConcurrent::run([] {
        InstalledNow now;
        now.launchers = readSystemLaunchers(launcherDirs());
        readInstalledNow(now);
        return now;
    }));
}

void Catalog::setInstalled(QSet<QString> refs)
{
    setInstalled(std::move(refs), false);
}

void Catalog::setInstalled(QSet<QString> refs, bool partChanged)
{
    const QHash<QString, QString> copiesBefore = m_systemCopies;
    const bool same = refs == m_installed;
    m_installed = std::move(refs);
    // an app on this PC shows the way it was installed: that is the one
    // the Library updates and Uninstall removes
    bool switched = false;
    for (App &app : m_apps)
        switched |= chooseFormat(app, m_installed);
    findSystemCopies();
    if (same && copiesBefore == m_systemCopies && !partChanged && !switched)
        return;
    if (!m_apps.isEmpty())
        Q_EMIT dataChanged(index(0), index(int(m_apps.size()) - 1),
                           {InstalledRole, SystemCopyRole, LibraryRole, SourceRole, RefRole, DesktopIdRole, FormatsRole});
    Q_EMIT installedChanged();
}

void Catalog::setSystemPart(SystemPart part)
{
    m_systemPart = std::move(part);
    setInstalled(m_installed, true);
}

bool Catalog::libraryShows(const App &app) const
{
    if (app.source == QLatin1String("apt")) {
        // an archive app: the person's own package, with a launcher the
        // Start menu shows
        return m_installed.contains(app.ref) && !m_systemPart.packages.contains(app.ref) && !neverInLibrary(app.ref)
            && !app.noDisplay && !m_systemPart.hiddenLaunchers.contains(app.desktopId);
    }
    if (m_installed.contains(app.ref))
        return true;
    // the system's copy of a listed app: only when Raye did not bring it
    const QString launcher = m_systemCopies.value(app.ref);
    if (launcher.isEmpty() || m_systemPart.hiddenLaunchers.contains(launcher))
        return false;
    const auto package = m_systemPart.launcherPackages.constFind(appKey(launcher));
    if (package == m_systemPart.launcherPackages.cend())
        return false; // nobody knows whose it is: not shown as the person's
    return package->isEmpty() || (!m_systemPart.packages.contains(*package) && !neverInLibrary(*package));
}

bool Catalog::inLibrary(const QString &ref) const
{
    for (const App &app : m_apps) {
        if (app.ref == ref)
            return libraryShows(app);
    }
    return false;
}

void Catalog::noteInstalled(const QString &ref, bool installed)
{
    QSet<QString> refs = m_installed;
    if (installed)
        refs.insert(ref);
    else
        refs.remove(ref);
    setInstalled(std::move(refs));
}

void Catalog::setSystemLaunchers(QList<SystemLauncher> launchers)
{
    m_launchers = std::move(launchers);
    setInstalled(m_installed);
}

void Catalog::findSystemCopies()
{
    m_systemCopies.clear();
    for (const App &app : std::as_const(m_apps)) {
        if (m_installed.contains(app.ref)) {
            // shown as its package, and that package is a part of Raye:
            // the system's copy, never the Store's to remove
            if (app.source == QLatin1String("apt") && !app.formats.isEmpty() && m_systemPart.packages.contains(app.ref))
                m_systemCopies.insert(app.ref, app.desktopId.isEmpty() ? app.ref + QStringLiteral(".desktop") : app.desktopId);
            continue;
        }
        if (m_launchers.isEmpty())
            continue;
        const QString launcher = systemLauncherFor(app, m_launchers);
        if (!launcher.isEmpty())
            m_systemCopies.insert(app.ref, launcher);
    }
}

QStringList Catalog::defaultWatchFiles()
{
    // Flatpak and the Windows tool publish a change marker. Dpkg rewrites its status file.
    return {QStringLiteral("/var/lib/flatpak/.changed"), QStringLiteral("/var/lib/dpkg/status"),
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                + QStringLiteral("/raye/windows/.changed")};
}

void Catalog::watchInstalled(const QStringList &files)
{
    m_watchFiles = files;
    if (!m_watcher) {
        m_watcher = new QFileSystemWatcher(this);
        m_installedLater.setSingleShot(true);
        m_installedLater.setInterval(700);
        connect(&m_installedLater, &QTimer::timeout, this, [this] {
            rewatch();
            refreshInstalled();
        });
        const auto later = [this] { m_installedLater.start(); };
        connect(m_watcher, &QFileSystemWatcher::fileChanged, this, later);
        connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, later);
    }
    rewatch();
}

void Catalog::rewatch()
{
    // a file replaced by a new one (dpkg renames its status into place)
    // drops out of the watch. Watch its nearest existing parent as well.
    QStringList directories;
    for (const QString &file : std::as_const(m_watchFiles)) {
        if (QFileInfo::exists(file) && !m_watcher->files().contains(file))
            m_watcher->addPath(file);
        QDir dir(QFileInfo(file).absolutePath());
        while (!dir.exists() && !dir.isRoot())
            dir.setPath(QFileInfo(dir.absolutePath()).absolutePath());
        if (dir.exists() && !directories.contains(dir.absolutePath()))
            directories.append(dir.absolutePath());
    }
    for (const QString &dir : m_watcher->directories()) {
        if (!directories.contains(dir))
            m_watcher->removePath(dir);
    }
    for (const QString &dir : directories) {
        if (!m_watcher->directories().contains(dir))
            m_watcher->addPath(dir);
    }
}

void Catalog::setApps(QList<App> apps)
{
    beginResetModel();
    m_apps = std::move(apps);
    for (App &app : m_apps)
        chooseFormat(app, m_installed);
    endResetModel();
}

void Catalog::setFeeds(Feeds feeds)
{
    m_feeds = std::move(feeds);
    Q_EMIT feedsChanged();
}

QStringList Catalog::feed(const QString &name) const
{
    if (name == QLatin1String("picks-of-the-week"))
        return m_feeds.picksOfTheWeek;
    return m_feeds.lists.value(name);
}

QStringList Catalog::windowsPrograms(const QString &which) const
{
    const bool optimizedOnly = which == QLatin1String("optimized");
    QHash<QString, const App *> byKey;
    for (const App &app : m_apps)
        byKey.insert(appKey(app.id), &app);
    QStringList ids;
    for (const QString &id : m_windowsOrder) {
        const App *app = byKey.value(appKey(id));
        if (!app || !app->listed || app->windowsState.isEmpty())
            continue;
        if (optimizedOnly && app->windowsState != QLatin1String("optimized"))
            continue;
        ids.append(app->id);
    }
    return ids;
}

QStringList Catalog::fromWindows() const
{
    // the catalog's own spelling of each id: Flathub renames by case alone
    QHash<QString, QString> listed;
    for (const App &app : m_apps) {
        if (app.listed)
            listed.insert(appKey(app.id).toLower(), app.id);
    }
    QStringList ids;
    for (const QString &id : alternativePicks(parseAlternatives(readSmall(alternativesFile())))) {
        const QString found = listed.value(appKey(id).toLower());
        if (!found.isEmpty() && !ids.contains(found))
            ids.append(found);
    }
    return ids;
}

int Catalog::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_apps.size());
}

QVariant Catalog::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const App &a = m_apps.at(index.row());
    switch (role) {
    case IdRole: return a.id;
    case Qt::DisplayRole:
    case NameRole: return a.name;
    case SummaryRole: return a.summary;
    case DescriptionRole: return a.description;
    case IconRole: return a.icon;
    case IconSizeRole: return a.iconSize;
    case ScreenshotRole: return a.screenshot;
    case ScreenshotsRole: {
        QVariantList list;
        for (const Screenshot &s : a.screenshots)
            list.append(QVariantMap{{QStringLiteral("thumb"), s.thumb}, {QStringLiteral("full"), s.full},
                                    {QStringLiteral("caption"), s.caption}});
        return list;
    }
    case VideosRole: return a.videos;
    case DeveloperRole: return a.developer;
    case LicenseRole: return a.license;
    case SourceRole: return a.source;
    case RefRole: return a.ref;
    case CategoriesRole: return a.categories;
    case KeywordsRole: return a.keywords;
    case InstalledRole: return isInstalled(a.ref);
    case SystemCopyRole: return m_systemCopies.value(a.ref);
    case LibraryRole: return libraryShows(a);
    case PreviewRole: return a.preview;
    case ReleasesRole: {
        QVariantList list;
        for (const Release &r : a.releases)
            list.append(QVariantMap{{QStringLiteral("version"), r.version}, {QStringLiteral("date"), r.date},
                                    {QStringLiteral("notes"), r.notes}});
        return list;
    }
    case MinimumAgeRole: return a.minimumAge;
    case BrandLightRole: return a.brandLight;
    case BrandDarkRole: return a.brandDark;
    case UrlsRole:
        return QVariantMap{{QStringLiteral("homepage"), a.homepage}, {QStringLiteral("help"), a.help},
                           {QStringLiteral("donate"), a.donate}, {QStringLiteral("bugtracker"), a.bugtracker},
                           {QStringLiteral("license"), a.licenseUrl}, {QStringLiteral("download"), a.downloadPage}};
    case DesktopIdRole: return a.desktopId;
    case IsFreeRole: return a.isFree;
    case VerifiedRole: return a.verified;
    case RecommendedRole: return a.recommended;
    case PopularityRole: return a.popularity;
    case TrendingRole: return a.trending;
    case UpdatedAtRole: return dateOrNothing(a.updatedAt);
    case AddedAtRole: return dateOrNothing(a.addedAt);
    case RatingAvgRole: return a.ratingAvg;
    case RatingCountRole: return a.ratingCount;
    case RatingHistogramRole: {
        QVariantList list;
        for (int n : a.ratingHistogram)
            list.append(n);
        return list;
    }
    case KindRole: return a.kind();
    case ListedRole: return a.listed;
    case WindowsStateRole: return a.windowsState;
    case WindowsNoteRole: return a.windowsNote;
    case DownloadSizeRole: return a.downloadSize;
    case WindowsAntiCheatRole: return a.windowsAntiCheat;
    case ReplacesRole: return a.replaces;
    case FormatsRole: {
        QVariantList list;
        for (const AppFormat &f : a.formats)
            list.append(QVariantMap{{QStringLiteral("source"), f.source}, {QStringLiteral("ref"), f.ref},
                                    {QStringLiteral("desktopId"), f.desktopId}, {QStringLiteral("installed"), isInstalled(f.ref)}});
        return list;
    }
    }
    return {};
}

QStringList Catalog::featuredIds() const
{
    return parseFeatured(readSmall(kShare + QStringLiteral("/extras.json")));
}

QVariantMap Catalog::find(const QString &appId) const
{
    const QString key = appKey(appId);
    // the exact id first; then without case, for links whose host part
    // came lower-cased ("appstream://com.discordapp.discord")
    int found = -1;
    for (int row = 0; row < m_apps.size() && found < 0; ++row) {
        if (appKey(m_apps.at(row).id) == key)
            found = row;
    }
    for (int row = 0; row < m_apps.size() && found < 0; ++row) {
        if (appKey(m_apps.at(row).id).compare(key, Qt::CaseInsensitive) == 0)
            found = row;
    }
    // the Start menu names an app by its launcher ("vlc", "firefox"):
    // the app that owns that launcher, or that the system's copy stands for
    for (int row = 0; row < m_apps.size() && found < 0 && !key.isEmpty(); ++row) {
        const App &app = m_apps.at(row);
        const QString launcher = m_systemCopies.value(app.ref);
        if ((!app.desktopId.isEmpty() && appKey(app.desktopId).compare(key, Qt::CaseInsensitive) == 0)
            || (!launcher.isEmpty() && appKey(launcher).compare(key, Qt::CaseInsensitive) == 0))
            found = row;
    }
    if (found < 0)
        return {};
    QVariantMap m;
    const auto roles = roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it)
        m.insert(QString::fromLatin1(it.value()), data(index(found), it.key()));
    return m;
}

QHash<int, QByteArray> Catalog::roleNames() const
{
    return {{IdRole, "appId"}, {NameRole, "name"}, {SummaryRole, "summary"},
            {DescriptionRole, "description"}, {IconRole, "iconSource"}, {IconSizeRole, "iconSize"},
            {ScreenshotRole, "screenshot"}, {ScreenshotsRole, "screenshots"}, {VideosRole, "videos"},
            {DeveloperRole, "developer"}, {LicenseRole, "license"}, {SourceRole, "source"},
            {RefRole, "ref"}, {CategoriesRole, "categories"}, {KeywordsRole, "keywords"},
            {InstalledRole, "installed"}, {SystemCopyRole, "systemCopy"}, {LibraryRole, "inLibrary"}, {PreviewRole, "preview"}, {ReleasesRole, "releases"},
            {MinimumAgeRole, "minimumAge"}, {BrandLightRole, "brandLight"}, {BrandDarkRole, "brandDark"},
            {UrlsRole, "urls"}, {DesktopIdRole, "desktopId"}, {IsFreeRole, "isFree"},
            {VerifiedRole, "verified"}, {RecommendedRole, "recommended"}, {PopularityRole, "popularity"}, {TrendingRole, "trending"},
            {UpdatedAtRole, "updatedAt"}, {AddedAtRole, "addedAt"}, {RatingAvgRole, "ratingAvg"},
            {RatingCountRole, "ratingCount"}, {RatingHistogramRole, "ratingHistogram"},
            {KindRole, "kind"}, {ListedRole, "listed"}, {WindowsStateRole, "windowsState"},
            {WindowsNoteRole, "windowsNote"}, {DownloadSizeRole, "downloadSize"},
            {WindowsAntiCheatRole, "windowsAntiCheat"}, {ReplacesRole, "replaces"}, {FormatsRole, "formats"}};
}

CatalogFilter::CatalogFilter(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    sort(0);
    for (auto sig : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
        connect(this, sig, this, &CatalogFilter::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &CatalogFilter::countChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &CatalogFilter::countChanged);
}

void CatalogFilter::setSourceModel(QAbstractItemModel *model)
{
    if (model == sourceModel())
        return;
    for (const QMetaObject::Connection &c : std::as_const(m_sourceConnections))
        disconnect(c);
    m_sourceConnections.clear();
    // connected before the base class, so the cache is stale before it looks
    if (model) {
        m_sourceConnections << connect(model, &QAbstractItemModel::modelAboutToBeReset, this, [this] { m_dirty = true; });
        auto later = [this] {
            m_dirty = true;
            // a change in one row can move others in or out (limit): redo all
            QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
        };
        m_sourceConnections << connect(model, &QAbstractItemModel::rowsInserted, this, later)
                            << connect(model, &QAbstractItemModel::rowsRemoved, this, later)
                            << connect(model, &QAbstractItemModel::dataChanged, this, later)
                            << connect(model, &QAbstractItemModel::layoutChanged, this, later);
    }
    m_dirty = true;
    QSortFilterProxyModel::setSourceModel(model);
}

void CatalogFilter::update()
{
    m_dirty = true;
    invalidate();
    Q_EMIT countChanged();
}

void CatalogFilter::setText(const QString &text) { assign(m_text, text); }
void CatalogFilter::setCategory(const QString &category) { assign(m_category, category); }
void CatalogFilter::setInstalledOnly(bool only) { assign(m_installedOnly, only); }
void CatalogFilter::setKind(const QString &kind) { assign(m_kind, kind); }
void CatalogFilter::setIds(const QStringList &ids) { assign(m_ids, ids); }
void CatalogFilter::setLimit(int limit) { assign(m_limit, qMax(0, limit)); }
void CatalogFilter::setMinRatingCount(int count) { assign(m_minRatingCount, qMax(0, count)); }
void CatalogFilter::setShowSystemPackages(bool show) { assign(m_showSystemPackages, show); }

void CatalogFilter::setSortBy(const QString &role)
{
    static const QStringList known{QStringLiteral("popularity"), QStringLiteral("name"), QStringLiteral("newest"),
                                   QStringLiteral("rating")};
    assign(m_sortBy, known.contains(role) ? role : known.first());
}

void CatalogFilter::rank() const
{
    m_dirty = false;
    m_rank.clear();
    const QAbstractItemModel *src = sourceModel();
    if (!src)
        return;

    struct Row {
        int row;
        int pos;
        int score;
        qint64 popularity;
        bool verified;
        qint64 newest;
        double average;
        int ratings;
        QString name;
        QString id;
    };
    QHash<QString, int> wanted;
    for (int i = 0; i < m_ids.size(); ++i)
        wanted.insert(appKey(m_ids.at(i)), i);
    const QString query = foldText(m_text).simplified();

    QList<Row> rows;
    const int n = src->rowCount();
    for (int r = 0; r < n; ++r) {
        const QModelIndex i = src->index(r, 0);
        auto role = [&i](int rl) { return i.data(rl); };
        if (m_installedOnly && !role(Catalog::LibraryRole).toBool())
            continue;
        if (!m_category.isEmpty() && !role(Catalog::CategoriesRole).toStringList().contains(m_category))
            continue;
        if (!m_kind.isEmpty() && role(Catalog::KindRole).toString() != m_kind)
            continue;
        // a game that can't run here is found by search, never browsed into
        if (query.isEmpty() && m_ids.isEmpty() && role(Catalog::WindowsStateRole).toString() == QLatin1String("blocked"))
            continue;
        const QString id = role(Catalog::IdRole).toString();
        int pos = 0;
        if (!m_ids.isEmpty()) {
            pos = wanted.value(appKey(id), -1);
            if (pos < 0)
                continue;
        }
        const int ratings = role(Catalog::RatingCountRole).toInt();
        if (ratings < m_minRatingCount)
            continue;
        // the library shows what is installed, listed or not
        const bool listed = role(Catalog::ListedRole).toBool() || m_installedOnly;
        const QString name = role(Catalog::NameRole).toString();
        int score = 0;
        if (!query.isEmpty()) {
            if (listed) {
                App probe;
                probe.name = name;
                probe.summary = role(Catalog::SummaryRole).toString();
                probe.keywords = role(Catalog::KeywordsRole).toStringList();
                score = searchScore(query, probe);
            } else if (m_showSystemPackages
                       && (foldText(name).simplified() == query || role(Catalog::RefRole).toString() == query)) {
                score = 100;
            }
            if (score == 0)
                continue;
        } else if (!listed) {
            continue;
        }
        const QDateTime added = role(Catalog::AddedAtRole).toDateTime();
        const QDateTime updated = role(Catalog::UpdatedAtRole).toDateTime();
        const qint64 newest = added.isValid() ? added.toSecsSinceEpoch() : updated.isValid() ? updated.toSecsSinceEpoch() : 0;
        rows.append(Row{r, pos, score, role(Catalog::PopularityRole).toLongLong(), role(Catalog::VerifiedRole).toBool(), newest,
                        role(Catalog::RatingAvgRole).toDouble(), ratings, foldText(name), id});
    }

    const QString by = m_sortBy;
    const bool curated = !m_ids.isEmpty();
    const bool searching = !query.isEmpty();
    std::stable_sort(rows.begin(), rows.end(), [&](const Row &a, const Row &b) {
        if (curated && a.pos != b.pos)
            return a.pos < b.pos;
        if (searching && a.score != b.score)
            return a.score > b.score;
        if (by == QLatin1String("name")) {
            if (a.name != b.name)
                return a.name < b.name;
        } else if (by == QLatin1String("newest")) {
            if (a.newest != b.newest)
                return a.newest > b.newest;
        } else if (by == QLatin1String("rating")) {
            const bool ea = a.ratings >= kEnoughRatings, eb = b.ratings >= kEnoughRatings;
            if (ea != eb)
                return ea;
            if (ea) {
                if (a.average != b.average)
                    return a.average > b.average;
                if (a.ratings != b.ratings)
                    return a.ratings > b.ratings;
            }
        }
        if (a.popularity != b.popularity)
            return a.popularity > b.popularity;
        if (a.verified != b.verified)
            return a.verified;
        if (a.name != b.name)
            return a.name < b.name;
        return a.id < b.id;
    });
    if (m_limit > 0 && rows.size() > m_limit)
        rows.resize(m_limit);
    for (int i = 0; i < rows.size(); ++i)
        m_rank.insert(rows.at(i).row, i);
}

bool CatalogFilter::filterAcceptsRow(int row, const QModelIndex &parent) const
{
    if (parent.isValid())
        return false;
    if (m_dirty)
        rank();
    return m_rank.contains(row);
}

bool CatalogFilter::lessThan(const QModelIndex &left, const QModelIndex &right) const
{
    if (m_dirty)
        rank();
    return m_rank.value(left.row(), INT_MAX) < m_rank.value(right.row(), INT_MAX);
}
