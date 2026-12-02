#pragma once

#include <QElapsedTimer>
#include <QMutex>
#include <QRegularExpression>
#include <QTextStream>
#include <QThreadPool>
#include <cstdlib>

// Message handlers outlive QCoreApplication and may run from static destructors
// or arbitrary threads, including after exit(). Keep their complete dependency
// graph alive until the OS reclaims the process. shutdown() drains queued work
// and routes later messages synchronously; it deliberately destroys nothing.
class LifetimeLogger
{
public:
    static LifetimeLogger& instance()
    {
        static auto* logger = new LifetimeLogger;
        return *logger;
    }

    void write(QString& message, bool asynchronous)
    {
        message.replace(m_Key, "&rikey=REDACTED");
        message.replace(m_KeyId, "&rikeyid=REDACTED");
        QMutexLocker submit(&m_SubmitMutex);
        if (asynchronous && !m_Shutdown) {
            m_Thread.start(new Task(*this, message));
        }
        else output(message);
    }

    void shutdown()
    {
        {
            QMutexLocker submit(&m_SubmitMutex);
            m_Shutdown = true;
        }
        m_Thread.waitForDone();
    }

    QElapsedTimer time;
    // Configured before handlers are installed; the device must live forever too.
    QTextStream stream{stderr};

private:
    class Task : public QRunnable
    {
    public:
        Task(LifetimeLogger& logger, const QString& message) : m_Logger(logger), m_Message(message) {}
        void run() override { m_Logger.output(m_Message); }
    private:
        LifetimeLogger& m_Logger;
        QString m_Message;
    };

    LifetimeLogger()
    {
        m_Thread.setMaxThreadCount(1);
        time.start();
        std::atexit([] { instance().shutdown(); });
    }
    void output(const QString& message)
    {
        QMutexLocker sink(&m_SinkMutex);
        stream << message;
        stream.flush();
    }
    QMutex m_SubmitMutex, m_SinkMutex;
    QThreadPool m_Thread;
    QRegularExpression m_Key{"&rikey=\\w+"}, m_KeyId{"&rikeyid=[\\d-]+"};
    bool m_Shutdown = false;
};
