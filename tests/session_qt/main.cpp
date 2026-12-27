#include "Fakes.h"

#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#include <process.h>
#include <streambuf>

#include "core/logging.h"

int g_failed = 0;

// SESSION_TRACE=1 with a case's name prints the core's log and every change of state, with
// milliseconds since the start.
bool g_trace = false;
int traceMs() {
    static const auto start = std::chrono::steady_clock::now();
    return int(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}
struct Stamped : std::streambuf { // the log writes whole lines, one thread at a time
    std::string line;
    int overflow(int c) override {
        if (c == '\n') {
            std::printf("%6d  %s\n", traceMs(), line.c_str());
            line.clear();
        } else if (c != EOF) {
            line.push_back(char(c));
        }
        return c;
    }
};

int main(int argc, char** argv) {
    // Nothing here may touch the user's data, whatever the caller forgot.
    qputenv("SYNCPLAY_TEST", "1");
    qputenv("QT_FORCE_STDERR_LOGGING", "1"); // what SAME() got, also in a pipe
    QTemporaryDir own;
    if (qEnvironmentVariableIsEmpty("SYNCPLAY_DATA_DIR"))
        qputenv("SYNCPLAY_DATA_DIR", QDir::toNativeSeparators(own.path()).toLocal8Bit());
    // A case and the programs it starts find each other's rooms, and nobody else's.
    if (argc > 1 && qEnvironmentVariableIsEmpty("SYNCPLAY_TEST_NET"))
        qputenv("SYNCPLAY_TEST_NET", "session" + QByteArray::number(_getpid()));
    QCoreApplication app(argc, argv);
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && qEnvironmentVariableIntValue("SESSION_TRACE")) {
        g_trace = true;
        traceMs();
        // A folder in the place of the log file: it cannot be opened then, and the log goes to cerr.
        QDir().mkpath(dataDir() + QStringLiteral("/syncplay.log"));
        std::cerr.rdbuf(new Stamped);
        SyncPlayLog::SetEnabled(true);
    }

    if (argc > 1) {
        for (Case* c = Case::first; c; c = c->next)
            if (qstrcmp(c->name, argv[1]) == 0) {
                c->run();
                std::printf("%s: %d failed\n", c->name, g_failed);
                std::fflush(stdout);
                // The singletons are never destroyed, as in the app.
                own.remove();
                _exit(g_failed ? 1 : 0);
            }
        std::printf("no case %s\n", argv[1]);
        return 2;
    }

    struct Run { Case* c; std::unique_ptr<QTemporaryDir> dir; std::unique_ptr<QProcess> process; QElapsedTimer since; };
    std::vector<Run> running;
    int bad = 0, count = 0;
    Case* next = Case::first;
    while (next || !running.empty()) {
        while (next && running.size() < 6) {
            Run r{next, std::make_unique<QTemporaryDir>(), std::make_unique<QProcess>(), {}};
            r.since.start();
            next = next->next;
            if (QByteArrayView(r.c->name).startsWith("child_"))
                continue; // started by another case
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SYNCPLAY_DATA_DIR"), QDir::toNativeSeparators(r.dir->path()));
            r.process->setProcessEnvironment(env);
            r.process->setProcessChannelMode(QProcess::MergedChannels);
            r.process->start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(r.c->name)});
            running.push_back(std::move(r));
            ++count;
        }
        for (size_t i = 0; i < running.size();) {
            QProcess& p = *running[i].process;
            if (p.state() != QProcess::NotRunning && !p.waitForFinished(10)) {
                if (running[i].since.elapsed() > 45000)
                    p.kill(); // our own child, stuck
                ++i;
                continue;
            }
            const bool ok = p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
            std::printf("%s  %s\n", ok ? "pass" : "FAIL", running[i].c->name);
            if (!ok) {
                ++bad;
                for (const auto& line : p.readAll().split('\n'))
                    if (!line.startsWith("ok  ")) std::printf("        %s\n", line.trimmed().constData());
            }
            running.erase(running.begin() + qsizetype(i));
        }
    }
    std::printf("%d cases, %d failed\n", count, bad);
    return bad ? 1 : 0;
}
