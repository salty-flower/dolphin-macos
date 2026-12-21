// SPDX-License-Identifier: LGPL-2.1-or-later
//
// End-to-end verification probe for quarantineitemaction.so against Dolphin.app's
// KF6 libraries: loads the plugin through KFileItemActions (the exact code path
// Dolphin's context menu uses) and exercises visibility, file vs directory menu
// shape, shallow vs recursive removal, symlink escape prevention, and error
// reporting.
//
//   quarantine-action-probe <plugin.so>

#include <KAbstractFileItemActionPlugin>
#include <KFileItem>
#include <KFileItemActions>
#include <KFileItemListProperties>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>

#include <signal.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace
{
void handleFifoWatchdog(int)
{
    static constexpr const char msg[] = "FAIL: FIFO test timed out\n";
    (void)::write(STDERR_FILENO, msg, sizeof(msg) - 1);
    ::_exit(1);
}

class AlarmGuard
{
public:
    explicit AlarmGuard(unsigned seconds)
    {
        struct sigaction act {
        };
        act.sa_handler = handleFifoWatchdog;
        sigemptyset(&act.sa_mask);
        ::sigaction(SIGALRM, &act, &m_prev);
        ::alarm(seconds);
    }
    ~AlarmGuard()
    {
        ::alarm(0);
        ::sigaction(SIGALRM, &m_prev, nullptr);
    }
    AlarmGuard(const AlarmGuard &) = delete;
    AlarmGuard &operator=(const AlarmGuard &) = delete;

private:
    struct sigaction m_prev {
    };
};

constexpr const char kAttr[] = "com.apple.quarantine";
constexpr const char kPayload[] = "0081;67660000;Safari;";

bool setQuarantine(const QString &path)
{
    const QByteArray enc = QFile::encodeName(path);
    return ::setxattr(enc.constData(), kAttr, kPayload, sizeof(kPayload) - 1, 0, XATTR_NOFOLLOW) == 0;
}

bool hasQuarantine(const QString &path)
{
    const QByteArray enc = QFile::encodeName(path);
    return ::getxattr(enc.constData(), kAttr, nullptr, 0, 0, XATTR_NOFOLLOW) >= 0;
}

QAction *findRemoveQuarantineAction(QMenu &menu)
{
    for (QAction *act : menu.actions()) {
        if (act->text().remove(QLatin1Char('&')) == QLatin1String("Remove Quarantine")) {
            return act;
        }
    }
    return nullptr;
}

void buildContextMenu(QMenu &menu, const QList<KFileItem> &items)
{
    menu.clear();
    KFileItemActions itemActions(&menu);
    itemActions.setParentWidget(&menu);
    itemActions.setItemListProperties(KFileItemListProperties(KFileItemList(items)));
    itemActions.addActionsTo(&menu, KFileItemActions::MenuActionSource::Plugins);
}
} // namespace

int main(int argc, char **argv)
{
    qputenv("QUARANTINE_ACTION_NONMODAL_ERRORS", "1");
    QApplication app(argc, argv);
    QTextStream err(stderr);
    QTextStream out(stdout);

    if (argc < 2) {
        err << "usage: quarantine-action-probe <plugin.so>\n";
        return 2;
    }

    const QString pluginPath = QString::fromLocal8Bit(argv[1]);
    const KPluginMetaData meta(pluginPath);
    if (!meta.isValid()) {
        err << "FAIL: invalid KPluginMetaData in " << pluginPath << "\n";
        return 1;
    }
    auto loaded = KPluginFactory::instantiatePlugin<KAbstractFileItemActionPlugin>(meta);
    if (!loaded) {
        err << "FAIL: instantiatePlugin failed: " << loaded.errorString << "\n";
        return 1;
    }
    out << "PASS: instantiated plugin '" << meta.name() << "' (icon=" << meta.iconName() << ")\n";

    QTemporaryDir tempDir;
    if (!tempDir.isValid()) {
        err << "FAIL: QTemporaryDir creation failed\n";
        return 1;
    }

    // 1. Clean plain file -> menu item hidden.
    const QString cleanFile = tempDir.filePath(QStringLiteral("clean.txt"));
    {
        QFile f(cleanFile);
        if (!f.open(QIODevice::WriteOnly) || f.write("hello") < 0) {
            err << "FAIL: could not write clean.txt\n";
            return 1;
        }
    }
    const KFileItem cleanItem(QUrl::fromLocalFile(cleanFile), QStringLiteral("text/plain"), S_IFREG);
    QMenu menu;
    buildContextMenu(menu, {cleanItem});
    if (findRemoveQuarantineAction(menu) != nullptr) {
        err << "FAIL: action was visible on a clean file\n";
        return 1;
    }
    out << "PASS: hidden on clean file\n";

    // 2. Quarantined plain file -> flat top-level action (no submenu), 1-click strips it.
    if (!setQuarantine(cleanFile) || !hasQuarantine(cleanFile)) {
        err << "FAIL: setxattr on plain file failed\n";
        return 1;
    }
    buildContextMenu(menu, {cleanItem});
    QAction *fileAct = findRemoveQuarantineAction(menu);
    if (!fileAct) {
        err << "FAIL: action missing on quarantined plain file\n";
        return 1;
    }
    if (fileAct->menu() != nullptr) {
        err << "FAIL: plain file should not have a submenu\n";
        return 1;
    }
    fileAct->trigger();
    if (hasQuarantine(cleanFile)) {
        err << "FAIL: plain file still quarantined after trigger\n";
        return 1;
    }
    buildContextMenu(menu, {cleanItem});
    if (findRemoveQuarantineAction(menu) != nullptr) {
        err << "FAIL: action remained visible after plain file was cleaned\n";
        return 1;
    }
    out << "PASS: flat 1-click removal on plain file\n";

    // 3. Directory / .app bundle with inner binary + external symlink escape attempt.
    const QString outsideTarget = tempDir.filePath(QStringLiteral("outside-secret.bin"));
    {
        QFile f(outsideTarget);
        if (!f.open(QIODevice::WriteOnly) || f.write("outside") < 0 || !setQuarantine(outsideTarget)) {
            err << "FAIL: could not prepare outside symlink target\n";
            return 1;
        }
    }
    const QString outsideDir = tempDir.filePath(QStringLiteral("outside-dir"));
    const QString outsideDirChild = outsideDir + QStringLiteral("/nested.bin");
    QDir().mkpath(outsideDir);
    {
        QFile f(outsideDirChild);
        if (!f.open(QIODevice::WriteOnly) || f.write("nested") < 0 || !setQuarantine(outsideDirChild)) {
            err << "FAIL: could not prepare outside directory target\n";
            return 1;
        }
    }

    const QString bundleDir = tempDir.filePath(QStringLiteral("Sample.app"));
    const QString macosDir = bundleDir + QStringLiteral("/Contents/MacOS");
    const QString innerBin = macosDir + QStringLiteral("/Sample");
    const QString fileLink = bundleDir + QStringLiteral("/Contents/escape-file");
    const QString dirLink = bundleDir + QStringLiteral("/Contents/escape-dir");
    QDir().mkpath(macosDir);
    {
        QFile f(innerBin);
        if (!f.open(QIODevice::WriteOnly) || f.write("macho") < 0) {
            err << "FAIL: could not create inner binary\n";
            return 1;
        }
    }
    if (::symlink(QFile::encodeName(outsideTarget).constData(), QFile::encodeName(fileLink).constData()) != 0
        || ::symlink(QFile::encodeName(outsideDir).constData(), QFile::encodeName(dirLink).constData()) != 0) {
        err << "FAIL: could not create symlinks inside bundle\n";
        return 1;
    }
    if (!setQuarantine(bundleDir) || !setQuarantine(innerBin)) {
        err << "FAIL: could not quarantine bundle tree\n";
        return 1;
    }

    const KFileItem bundleItem(QUrl::fromLocalFile(bundleDir), QStringLiteral("inode/directory"), S_IFDIR);
    buildContextMenu(menu, {bundleItem});
    QAction *bundleAct = findRemoveQuarantineAction(menu);
    if (!bundleAct || !bundleAct->menu()) {
        err << "FAIL: directory/bundle selection did not expose a submenu\n";
        return 1;
    }
    const QList<QAction *> subActions = bundleAct->menu()->actions();
    if (subActions.size() != 2) {
        err << "FAIL: expected 2 submenu actions, got " << subActions.size() << "\n";
        return 1;
    }

    // 3a. Trigger "Selected Item Only" -> outer Sample.app cleared, inner binary still quarantined.
    subActions.at(1)->trigger();
    if (hasQuarantine(bundleDir)) {
        err << "FAIL: Selected Item Only did not strip outer bundle directory\n";
        return 1;
    }
    if (!hasQuarantine(innerBin)) {
        err << "FAIL: Selected Item Only stripped inner binary when it should not\n";
        return 1;
    }
    out << "PASS: 'Selected Item Only' stripped only the outer bundle\n";

    // 3b. Re-open menu on Sample.app -> BFS probe finds innerBin (fileLink is
    //     still clean here) and keeps the menu visible.
    buildContextMenu(menu, {bundleItem});
    bundleAct = findRemoveQuarantineAction(menu);
    if (!bundleAct || !bundleAct->menu()) {
        err << "FAIL: BFS probe did not detect quarantined inner binary when outer dir was clean\n";
        return 1;
    }

    // Quarantine the symlink inode itself before testing recursive removal.
    if (!setQuarantine(fileLink)) {
        err << "FAIL: could not quarantine fileLink\n";
        return 1;
    }

    // 3c. Trigger "Recursive (Bundle & Contents)" -> innerBin and symlink inode cleared,
    //     but external symlink targets (outsideTarget and outsideDirChild) remain untouched!
    bundleAct->menu()->actions().at(0)->trigger();
    if (hasQuarantine(innerBin) || hasQuarantine(fileLink)) {
        err << "FAIL: Recursive removal left quarantine inside bundle\n";
        return 1;
    }
    if (!hasQuarantine(outsideTarget) || !hasQuarantine(outsideDirChild)) {
        err << "FAIL: Recursive removal followed a symlink outside the bundle!\n";
        return 1;
    }

    buildContextMenu(menu, {bundleItem});
    if (findRemoveQuarantineAction(menu) != nullptr) {
        err << "FAIL: action still visible on fully cleaned bundle\n";
        return 1;
    }
    out << "PASS: 'Recursive' cleaned bundle contents without crossing symlinks\n";

    // 4. Read-only (0444) quarantined file -> still offered, and failure surfaces error details.
    const QString lockedFile = tempDir.filePath(QStringLiteral("locked.bin"));
    {
        QFile f(lockedFile);
        if (!f.open(QIODevice::WriteOnly) || f.write("locked") < 0 || !setQuarantine(lockedFile)) {
            err << "FAIL: could not prepare locked.bin\n";
            return 1;
        }
    }
    if (::chmod(QFile::encodeName(lockedFile).constData(), 0444) != 0) {
        err << "FAIL: chmod 0444 failed\n";
        return 1;
    }

    QString capturedError;
    {
        QMenu errMenu;
        KFileItemActions liveActions(&errMenu);
        QObject::connect(&liveActions, &KFileItemActions::error, &errMenu, [&](const QString &msg) {
            capturedError = msg;
        });
        liveActions.setParentWidget(&errMenu);
        const KFileItem lockedItem(QUrl::fromLocalFile(lockedFile), QStringLiteral("application/octet-stream"), S_IFREG);
        liveActions.setItemListProperties(KFileItemListProperties(KFileItemList{lockedItem}));
        liveActions.addActionsTo(&errMenu, KFileItemActions::MenuActionSource::Plugins);
        QAction *lockedAct = findRemoveQuarantineAction(errMenu);
        if (!lockedAct) {
            err << "FAIL: action missing on read-only 0444 quarantined file\n";
            ::chmod(QFile::encodeName(lockedFile).constData(), 0644);
            return 1;
        }
        lockedAct->trigger();
    }
    ::chmod(QFile::encodeName(lockedFile).constData(), 0644);
    if (!capturedError.contains(QStringLiteral("locked.bin"))) {
        err << "FAIL: expected error report mentioning locked.bin, got: " << capturedError << "\n";
        return 1;
    }
    out << "PASS: permission error surfaced cleanly\n";

    // 5. Folder containing a named pipe (FIFO) with no writer -> must not hang
    //    during menu inspection or recursive removal, and still cleans siblings.
    {
        AlarmGuard watchdog(5);
        const QString fifoDir = tempDir.filePath(QStringLiteral("fifo-dir"));
        const QString fifoPath = fifoDir + QStringLiteral("/pipe");
        const QString fifoSibling = fifoDir + QStringLiteral("/payload.bin");
        QDir().mkpath(fifoDir);
        if (::mkfifo(QFile::encodeName(fifoPath).constData(), 0600) != 0) {
            err << "FAIL: mkfifo failed\n";
            return 1;
        }
        const KFileItem fifoDirItem(QUrl::fromLocalFile(fifoDir), QStringLiteral("inode/directory"), S_IFDIR);
        buildContextMenu(menu, {fifoDirItem});
        if (findRemoveQuarantineAction(menu) != nullptr) {
            err << "FAIL: action was visible on clean FIFO folder\n";
            return 1;
        }
        {
            QFile f(fifoSibling);
            if (!f.open(QIODevice::WriteOnly) || f.write("sibling") < 0 || !setQuarantine(fifoSibling)) {
                err << "FAIL: could not prepare fifo sibling file\n";
                return 1;
            }
        }
        buildContextMenu(menu, {fifoDirItem});
        QAction *fifoAct = findRemoveQuarantineAction(menu);
        if (!fifoAct || !fifoAct->menu()) {
            err << "FAIL: action missing on FIFO folder with quarantined sibling\n";
            return 1;
        }
        fifoAct->menu()->actions().at(0)->trigger();
        if (hasQuarantine(fifoSibling)) {
            err << "FAIL: recursive removal did not clean sibling in FIFO folder\n";
            return 1;
        }
    }
    out << "PASS: FIFO folder inspected and cleaned without hanging\n";

    // 6. Selected file replaced while context menu is open -> fail closed and
    //    leave replacement quarantined.
    const QString swapTarget = tempDir.filePath(QStringLiteral("swap-target.bin"));
    const QString swapReplacement = tempDir.filePath(QStringLiteral("swap-replacement.bin"));
    {
        QFile f1(swapTarget);
        QFile f2(swapReplacement);
        if (!f1.open(QIODevice::WriteOnly) || f1.write("orig") < 0 || !setQuarantine(swapTarget)
            || !f2.open(QIODevice::WriteOnly) || f2.write("repl") < 0 || !setQuarantine(swapReplacement)) {
            err << "FAIL: could not prepare swap test files\n";
            return 1;
        }
    }
    capturedError.clear();
    {
        QMenu swapMenu;
        KFileItemActions liveActions(&swapMenu);
        QObject::connect(&liveActions, &KFileItemActions::error, &swapMenu, [&](const QString &msg) {
            capturedError = msg;
        });
        liveActions.setParentWidget(&swapMenu);
        const KFileItem swapItem(QUrl::fromLocalFile(swapTarget), QStringLiteral("application/octet-stream"), S_IFREG);
        liveActions.setItemListProperties(KFileItemListProperties(KFileItemList{swapItem}));
        liveActions.addActionsTo(&swapMenu, KFileItemActions::MenuActionSource::Plugins);
        QAction *swapAct = findRemoveQuarantineAction(swapMenu);
        if (!swapAct) {
            err << "FAIL: action missing on swap-target.bin\n";
            return 1;
        }
        if (::rename(QFile::encodeName(swapReplacement).constData(), QFile::encodeName(swapTarget).constData()) != 0) {
            err << "FAIL: rename replacement over target failed\n";
            return 1;
        }
        swapAct->trigger();
    }
    if (!hasQuarantine(swapTarget)) {
        err << "FAIL: replacement file lost com.apple.quarantine after swap!\n";
        return 1;
    }
    if (!capturedError.contains(QStringLiteral("swap-target.bin"))) {
        err << "FAIL: expected swap error mentioning swap-target.bin, got: " << capturedError << "\n";
        return 1;
    }
    out << "PASS: replaced selection failed closed\n";

    // 7. Partial multi-selection where one root disappears before trigger ->
    //    cleans the surviving file and reports the missing item.
    const QString keepFile = tempDir.filePath(QStringLiteral("keep.bin"));
    const QString vanishedFile = tempDir.filePath(QStringLiteral("vanished.bin"));
    {
        QFile f1(keepFile);
        QFile f2(vanishedFile);
        if (!f1.open(QIODevice::WriteOnly) || f1.write("keep") < 0 || !setQuarantine(keepFile)
            || !f2.open(QIODevice::WriteOnly) || f2.write("gone") < 0 || !setQuarantine(vanishedFile)) {
            err << "FAIL: could not prepare partial-selection test files\n";
            return 1;
        }
    }
    capturedError.clear();
    {
        QMenu partialMenu;
        KFileItemActions liveActions(&partialMenu);
        QObject::connect(&liveActions, &KFileItemActions::error, &partialMenu, [&](const QString &msg) {
            capturedError = msg;
        });
        liveActions.setParentWidget(&partialMenu);
        const KFileItem keepItem(QUrl::fromLocalFile(keepFile), QStringLiteral("application/octet-stream"), S_IFREG);
        const KFileItem vanishedItem(QUrl::fromLocalFile(vanishedFile), QStringLiteral("application/octet-stream"), S_IFREG);
        liveActions.setItemListProperties(KFileItemListProperties(KFileItemList{keepItem, vanishedItem}));
        liveActions.addActionsTo(&partialMenu, KFileItemActions::MenuActionSource::Plugins);
        QAction *partialAct = findRemoveQuarantineAction(partialMenu);
        if (!partialAct) {
            err << "FAIL: action missing on partial selection\n";
            return 1;
        }
        if (::unlink(QFile::encodeName(vanishedFile).constData()) != 0) {
            err << "FAIL: unlink vanished.bin failed\n";
            return 1;
        }
        partialAct->trigger();
    }
    if (hasQuarantine(keepFile)) {
        err << "FAIL: surviving file still quarantined after partial selection\n";
        return 1;
    }
    if (!capturedError.contains(QStringLiteral("vanished.bin"))) {
        err << "FAIL: expected partial-selection error mentioning vanished.bin, got: " << capturedError << "\n";
        return 1;
    }
    out << "PASS: partial selection reported missing item\n";

    return 0;
}
