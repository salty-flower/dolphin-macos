// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Context-menu action for Dolphin on macOS that strips Gatekeeper's
// com.apple.quarantine extended attribute.
//
// Plain files get a single top-level "Remove Quarantine" action; selections
// containing a directory or .app bundle get a two-item submenu ("Recursive"
// vs "Selected Item(s) Only"). Every filesystem access goes through O_SYMLINK
// descriptors and openat/fgetxattr/fremovexattr so symlinks inside an
// untrusted directory or archive are never followed.

#include <KAbstractFileItemActionPlugin>
#include <KFileItemListProperties>
#include <KPluginFactory>

#include <QAction>
#include <QByteArray>
#include <QFile>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QWidget>

#include <chrono>
#include <cstring>
#include <deque>
#include <set>
#include <utility>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace
{
constexpr const char kQuarantineAttr[] = "com.apple.quarantine";
constexpr int kProbeMaxEntries = 512;
constexpr auto kProbeBudget = std::chrono::milliseconds(15);
constexpr int kMaxDisplayedErrors = 10;

class UniqueFd
{
public:
    UniqueFd() = default;
    explicit UniqueFd(int fd)
        : m_fd(fd)
    {
    }
    ~UniqueFd()
    {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
    }
    UniqueFd(UniqueFd &&other) noexcept
        : m_fd(std::exchange(other.m_fd, -1))
    {
    }
    UniqueFd &operator=(UniqueFd &&other) noexcept
    {
        if (this != &other) {
            if (m_fd >= 0) {
                ::close(m_fd);
            }
            m_fd = std::exchange(other.m_fd, -1);
        }
        return *this;
    }
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;

    int get() const
    {
        return m_fd;
    }
    int release()
    {
        return std::exchange(m_fd, -1);
    }

private:
    int m_fd = -1;
};

class UniqueDir
{
public:
    explicit UniqueDir(DIR *dir)
        : m_dir(dir)
    {
    }
    ~UniqueDir()
    {
        if (m_dir) {
            ::closedir(m_dir);
        }
    }
    UniqueDir(const UniqueDir &) = delete;
    UniqueDir &operator=(const UniqueDir &) = delete;

    DIR *get() const
    {
        return m_dir;
    }
    explicit operator bool() const
    {
        return m_dir != nullptr;
    }

private:
    DIR *m_dir = nullptr;
};

using InodeKey = std::pair<dev_t, ino_t>;

bool isDotOrDotDot(const char *name)
{
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

// On Darwin, O_SYMLINK opens a symlink inode itself without following the
// final path component (combining O_NOFOLLOW with O_SYMLINK returns ELOOP).
// O_EVTONLY is the fallback for execute-only (0111) or write-only (0200)
// non-directory files whose owner can still inspect or strip xattrs.
int openRootNoFollow(const QByteArray &encodedPath)
{
    int fd = ::open(encodedPath.constData(), O_RDONLY | O_SYMLINK | O_CLOEXEC);
#ifdef O_EVTONLY
    if (fd < 0 && errno == EACCES) {
        fd = ::open(encodedPath.constData(), O_EVTONLY | O_SYMLINK | O_CLOEXEC);
    }
#endif
    return fd;
}

int openChildNoFollow(int dirFd, const char *name)
{
    int fd = ::openat(dirFd, name, O_RDONLY | O_SYMLINK | O_CLOEXEC);
#ifdef O_EVTONLY
    if (fd < 0 && errno == EACCES) {
        fd = ::openat(dirFd, name, O_EVTONLY | O_SYMLINK | O_CLOEXEC);
    }
#endif
    return fd;
}

bool hasQuarantineFd(int fd)
{
    return ::fgetxattr(fd, kQuarantineAttr, nullptr, 0, 0, 0) >= 0;
}

QString joinDisplayPath(const QString &base, const char *childName)
{
    const QString child = QFile::decodeName(childName);
    if (base.endsWith(QLatin1Char('/'))) {
        return base + child;
    }
    return base + QLatin1Char('/') + child;
}

QString formatErrno(const QString &displayPath, int err)
{
    return QStringLiteral("%1: %2").arg(displayPath, QString::fromLocal8Bit(::strerror(err)));
}

struct SelectionInspection {
    QStringList localPaths;
    bool anyDirectory = false;
    bool anyQuarantined = false;
};

SelectionInspection inspectSelection(const QList<QUrl> &urls)
{
    SelectionInspection result;
    if (urls.isEmpty()) {
        return result;
    }

    for (const QUrl &url : urls) {
        if (!url.isLocalFile()) {
            return {};
        }
        const QString local = url.toLocalFile();
        if (!local.isEmpty()) {
            result.localPaths.append(local);
        }
    }
    if (result.localPaths.isEmpty()) {
        return {};
    }

    std::deque<UniqueFd> dirQueue;
    std::set<InodeKey> visitedDirs;

    for (const QString &path : std::as_const(result.localPaths)) {
        UniqueFd fd(openRootNoFollow(QFile::encodeName(path)));
        if (fd.get() < 0) {
            continue;
        }
        if (!result.anyQuarantined && hasQuarantineFd(fd.get())) {
            result.anyQuarantined = true;
        }
        struct stat st {
        };
        if (::fstat(fd.get(), &st) == 0 && S_ISDIR(st.st_mode)) {
            result.anyDirectory = true;
            if (!result.anyQuarantined && visitedDirs.insert({st.st_dev, st.st_ino}).second) {
                dirQueue.push_back(std::move(fd));
            }
        }
    }

    if (result.anyQuarantined || dirQueue.empty()) {
        return result;
    }

    // Breadth-first bounded probe so inner bundle payloads (e.g.
    // Foo.app/Contents/MacOS/Foo) are found even when the outer folder's own
    // attribute was already cleared, without stalling right-click on huge trees.
    const auto deadline = std::chrono::steady_clock::now() + kProbeBudget;
    int inspected = 0;

    while (!dirQueue.empty()) {
        UniqueFd dirFd = std::move(dirQueue.front());
        dirQueue.pop_front();

        UniqueDir dir(::fdopendir(dirFd.release()));
        if (!dir) {
            continue;
        }

        while (struct dirent *entry = ::readdir(dir.get())) {
            if (isDotOrDotDot(entry->d_name)) {
                continue;
            }
            ++inspected;
            if (inspected > kProbeMaxEntries || ((inspected & 31) == 0 && std::chrono::steady_clock::now() >= deadline)) {
                return result;
            }

            UniqueFd childFd(openChildNoFollow(::dirfd(dir.get()), entry->d_name));
            if (childFd.get() < 0) {
                continue;
            }
            if (hasQuarantineFd(childFd.get())) {
                result.anyQuarantined = true;
                return result;
            }
            if (entry->d_type == DT_DIR || entry->d_type == DT_UNKNOWN) {
                struct stat st {
                };
                if (::fstat(childFd.get(), &st) == 0 && S_ISDIR(st.st_mode)) {
                    if (visitedDirs.insert({st.st_dev, st.st_ino}).second) {
                        dirQueue.push_back(std::move(childFd));
                    }
                }
            }
        }
    }

    return result;
}

void stripOpenFd(UniqueFd fd, const QString &displayPath, bool recursive, std::set<InodeKey> &visitedDirs, QStringList &errors)
{
    if (::fremovexattr(fd.get(), kQuarantineAttr, 0) < 0 && errno != ENOATTR) {
        errors.append(formatErrno(displayPath, errno));
    }
    if (!recursive) {
        return;
    }

    struct stat st {
    };
    if (::fstat(fd.get(), &st) < 0) {
        errors.append(formatErrno(displayPath, errno));
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        return;
    }
    if (!visitedDirs.insert({st.st_dev, st.st_ino}).second) {
        return;
    }

    UniqueDir dir(::fdopendir(fd.release()));
    if (!dir) {
        errors.append(formatErrno(displayPath, errno));
        return;
    }

    for (;;) {
        errno = 0;
        struct dirent *entry = ::readdir(dir.get());
        if (!entry) {
            if (errno != 0) {
                errors.append(formatErrno(displayPath, errno));
            }
            break;
        }
        if (isDotOrDotDot(entry->d_name)) {
            continue;
        }

        const QString childPath = joinDisplayPath(displayPath, entry->d_name);
        UniqueFd childFd(openChildNoFollow(::dirfd(dir.get()), entry->d_name));
        if (childFd.get() < 0) {
            if (errno != ENOENT) {
                errors.append(formatErrno(childPath, errno));
            }
            continue;
        }

        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) {
            if (::fremovexattr(childFd.get(), kQuarantineAttr, 0) < 0 && errno != ENOATTR) {
                errors.append(formatErrno(childPath, errno));
            }
            continue;
        }

        stripOpenFd(std::move(childFd), childPath, true, visitedDirs, errors);
    }
}

QStringList removeQuarantine(const QStringList &paths, bool recursive)
{
    QStringList errors;
    std::set<InodeKey> visitedDirs;

    for (const QString &path : paths) {
        UniqueFd fd(openRootNoFollow(QFile::encodeName(path)));
        if (fd.get() < 0) {
            if (errno != ENOENT) {
                errors.append(formatErrno(path, errno));
            }
            continue;
        }
        stripOpenFd(std::move(fd), path, recursive, visitedDirs, errors);
    }

    return errors;
}

QString formatErrorSummary(const QStringList &errors)
{
    QStringList shown = errors.mid(0, kMaxDisplayedErrors);
    if (errors.size() > kMaxDisplayedErrors) {
        shown.append(QStringLiteral("…and %1 more.").arg(errors.size() - kMaxDisplayedErrors));
    }
    return QStringLiteral("Could not remove com.apple.quarantine:\n\n%1").arg(shown.join(QLatin1Char('\n')));
}
} // namespace

class QuarantineFileItemAction : public KAbstractFileItemActionPlugin
{
    Q_OBJECT

public:
    QuarantineFileItemAction(QObject *parent, const QVariantList &args)
        : KAbstractFileItemActionPlugin(parent)
    {
        Q_UNUSED(args);
    }

    QList<QAction *> actions(const KFileItemListProperties &fileItemInfos, QWidget *parentWidget) override
    {
        const SelectionInspection selection = inspectSelection(fileItemInfos.urlList());
        if (!selection.anyQuarantined) {
            return {};
        }

        QObject *owner = parentWidget ? static_cast<QObject *>(parentWidget) : static_cast<QObject *>(this);
        const QIcon icon = QIcon::fromTheme(QStringLiteral("unlock"));
        const QPointer<QWidget> dialogParent(parentWidget);
        const QPointer<QuarantineFileItemAction> self(this);
        const QStringList paths = selection.localPaths;

        auto runRemoval = [self, paths, dialogParent](bool recursive) {
            const QStringList errors = removeQuarantine(paths, recursive);
            if (errors.isEmpty()) {
                return;
            }
            const QString summary = formatErrorSummary(errors);
            if (qEnvironmentVariableIsSet("QUARANTINE_ACTION_NONMODAL_ERRORS")) {
                if (self) {
                    Q_EMIT self->error(summary);
                }
                return;
            }
            QMessageBox::critical(dialogParent.data(), QStringLiteral("Remove Quarantine"), summary);
        };

        auto *rootAction = new QAction(icon, QStringLiteral("Remove Quarantine"), owner);
        if (!selection.anyDirectory) {
            connect(rootAction, &QAction::triggered, rootAction, [runRemoval]() {
                runRemoval(false);
            });
            return {rootAction};
        }

        auto *subMenu = new QMenu(parentWidget);
        if (!parentWidget) {
            connect(rootAction, &QObject::destroyed, subMenu, &QObject::deleteLater);
        }

        QAction *recursiveAction = subMenu->addAction(QStringLiteral("Recursive (Bundle && Contents)"));
        connect(recursiveAction, &QAction::triggered, recursiveAction, [runRemoval]() {
            runRemoval(true);
        });

        const QString shallowLabel =
            paths.size() > 1 ? QStringLiteral("Selected Items Only") : QStringLiteral("Selected Item Only");
        QAction *shallowAction = subMenu->addAction(shallowLabel);
        connect(shallowAction, &QAction::triggered, shallowAction, [runRemoval]() {
            runRemoval(false);
        });

        rootAction->setMenu(subMenu);
        return {rootAction};
    }
};

K_PLUGIN_CLASS_WITH_JSON(QuarantineFileItemAction, "quarantineitemaction.json")

#include "quarantineitemaction.moc"
