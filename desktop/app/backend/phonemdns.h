#pragma once

#include "phonebackend.h"

#include <QMap>
#include <QObject>

namespace QMdnsEngine {
class AbstractServer;
class Browser;
class Cache;
class Resolver;
class Service;
}

// Owns the browse/resolve lifetime only. It never invokes adb.
class PhoneMdns : public QObject
{
    Q_OBJECT
public:
    explicit PhoneMdns(QObject* parent = nullptr) : QObject(parent) {}
    ~PhoneMdns() override;
    void start(QMdnsEngine::AbstractServer* server = nullptr);
    void stop();
    QVector<PhoneBackend::WirelessService> services() const;
signals:
    void servicesChanged();
private:
    void update(const QMdnsEngine::Service& service);
    struct Entry {
        QByteArray hostname;
        quint16 port;
        QMdnsEngine::Resolver* resolver;
        QStringList endpoints;
    };
    QObject* m_Context = nullptr;
    QMdnsEngine::AbstractServer* m_Server = nullptr;
    QMdnsEngine::Cache* m_Cache = nullptr;
    QMdnsEngine::Browser* m_Browser = nullptr;
    QMap<QString, Entry> m_Services;
};
