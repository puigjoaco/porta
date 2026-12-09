#pragma once

#include <QObject>
#include <QVariantMap>
#include <atomic>
#include <functional>

// Runs only on the camera worker, using its own event loop. The stream/UI never
// waits for a permission dialog. Caller owns the returned fd, or receives -1.
class CameraPortal : public QObject
{
    Q_OBJECT
public:
    ~CameraPortal() override;
    int open(const std::atomic<bool>& stopping, bool reportErrors = true, const std::function<bool()>& cancelled = {});
    bool retryable() const { return m_Retryable; }
private slots:
    void response(uint code, const QVariantMap& results);
private:
    QString m_ConnectionName;
    bool m_Responded = false;
    bool m_Retryable = true;
    uint m_Response = 2;
};
