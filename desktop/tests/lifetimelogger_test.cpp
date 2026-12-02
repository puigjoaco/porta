#include "../app/lifetimelogger.h"
#include <QCoreApplication>
#include <QProcess>
#include <cassert>
#include <thread>
#include <vector>

static void handler(QtMsgType, const QMessageLogContext&, const QString& input)
{
    auto message = input + '\n';
    LifetimeLogger::instance().write(message, true);
}

static bool childMode = false;

// Constructed before main, destroyed after the atexit logger drain.
static struct LateLog {
    ~LateLog()
    {
        if (!childMode) return;
        qWarning("static destructor message &rikey=abc123&rikeyid=-123");
        std::thread([] { qWarning("static destructor thread message"); }).join();
    }
} lateLog;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc > 1) {
        childMode = true;
        LifetimeLogger::instance();
        qInstallMessageHandler(handler);
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; ++i) threads.emplace_back([] {
            for (int j = 0; j < 100; ++j) qWarning("queued thread message");
        });
        // Drain while producers still submit: late messages must use the live
        // synchronous sink, never touch a destroyed thread pool or device.
        if (app.arguments().contains("--shutdown")) LifetimeLogger::instance().shutdown();
        for (auto& thread : threads) thread.join();
        if (app.arguments().contains("--exit")) std::exit(7);
        return 7;
    }
    for (const auto& mode : {"--return", "--exit", "--shutdown"}) {
        QProcess child;
        child.start(app.applicationFilePath(), {mode});
        assert(child.waitForFinished(10000));
        assert(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 7);
        const auto output = child.readAllStandardError();
        assert(output.count("queued thread message") == 800);
        assert(output.contains("static destructor message &rikey=REDACTED&rikeyid=REDACTED"));
        assert(output.contains("static destructor thread message"));
        assert(!output.contains("abc123") && !output.contains("-123"));
    }
    qInfo("Concurrent logging, shutdown, return, exit and static destruction passed");
}
