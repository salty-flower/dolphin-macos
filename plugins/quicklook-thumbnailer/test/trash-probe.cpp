// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Moves a file to the trash, finds it in trash:/, restores it and checks it is
// back, all without a D-Bus session. Run with the environment of a plain app
// launch (no DBUS_LAUNCHD_SESSION_BUS_SOCKET) to show the trash worker does not
// need a bus.
//   trash-probe <path of a scratch directory>

#include <KIO/CopyJob>
#include <KIO/ListJob>
#include <KIO/RestoreJob>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

namespace
{
QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

// Runs the event loop until the job ends, with a timeout so a hang is a failure.
bool finished(KJob *job, int timeoutMs = 20000)
{
    // A finished job deletes itself, so its outcome is read inside the signal.
    bool done = false;
    int error = 0;
    QString errorText;
    QObject::connect(job, &KJob::result, qApp, [&](KJob *finishedJob) {
        done = true;
        error = finishedJob->error();
        errorText = finishedJob->errorString();
        qApp->quit();
    });
    QTimer::singleShot(timeoutMs, qApp, [&]() {
        qApp->quit();
    });
    qApp->exec();
    if (!done) {
        out() << "  timed out\n";
        return false;
    }
    if (error) {
        out() << "  error: " << errorText << "\n";
        return false;
    }
    return true;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 2) {
        out() << "usage: trash-probe <scratch dir>\n";
        return 2;
    }
    const QString dir = QString::fromLocal8Bit(argv[1]);
    const QString name = QStringLiteral("trash-probe-file.txt");
    const QString path = QDir(dir).filePath(name);
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            out() << "cannot create " << path << "\n";
            return 1;
        }
        file.write("trash probe\n");
    }

    out() << "1. move to trash\n";
    if (!finished(KIO::trash(QUrl::fromLocalFile(path), KIO::HideProgressInfo))) {
        return 1;
    }
    out() << "   file gone from disk: " << !QFile::exists(path) << "\n";

    out() << "2. list trash:/\n";
    QUrl trashed;
    {
        KIO::ListJob *job = KIO::listDir(QUrl(QStringLiteral("trash:/")), KIO::HideProgressInfo);
        QObject::connect(job, &KIO::ListJob::entries, &app, [&](KIO::Job *, const KIO::UDSEntryList &entries) {
            for (const KIO::UDSEntry &entry : entries) {
                if (entry.stringValue(KIO::UDSEntry::UDS_DISPLAY_NAME) == name) {
                    trashed = QUrl(QStringLiteral("trash:/") + entry.stringValue(KIO::UDSEntry::UDS_NAME));
                }
            }
        });
        if (!finished(job)) {
            return 1;
        }
    }
    out() << "   found: " << trashed.toString() << "\n";
    if (trashed.isEmpty()) {
        return 1;
    }

    out() << "3. restore\n";
    if (!finished(KIO::restoreFromTrash({trashed}, KIO::HideProgressInfo))) {
        return 1;
    }
    const bool back = QFile::exists(path);
    out() << "   file back on disk: " << back << "\n";
    QFile::remove(path);
    return back ? 0 : 1;
}
