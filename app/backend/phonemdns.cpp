#include "phonemdns.h"

#include <qmdnsengine/browser.h>
#include <qmdnsengine/cache.h>
#include <qmdnsengine/dns.h>
#include <qmdnsengine/record.h>
#include <qmdnsengine/resolver.h>
#include <qmdnsengine/server.h>
#include <qmdnsengine/service.h>
#include <QTimer>

PhoneMdns::~PhoneMdns() { stop(); }

void PhoneMdns::start(QMdnsEngine::AbstractServer* server)
{
    if (m_Context) return;
    m_Context = new QObject(this);
    m_Server = server ? server : new QMdnsEngine::Server(m_Context);
    m_Cache = new QMdnsEngine::Cache(m_Context);
    m_Browser = new QMdnsEngine::Browser(m_Server, "_adb-tls-connect._tcp.local.", m_Cache, m_Context);
    connect(m_Browser, &QMdnsEngine::Browser::serviceAdded, this, &PhoneMdns::update);
    connect(m_Browser, &QMdnsEngine::Browser::serviceUpdated, this, &PhoneMdns::update);
    connect(m_Browser, &QMdnsEngine::Browser::serviceRemoved, this, [this](const QMdnsEngine::Service& service) {
        const auto name = QString::fromUtf8(service.name());
        auto it = m_Services.find(name);
        if (it == m_Services.end()) return;
        delete it->resolver;
        m_Services.erase(it);
        emit servicesChanged();
    });
}

void PhoneMdns::stop()
{
    // Resolvers and browser must go away before their server/cache.
    for (const auto& entry : std::as_const(m_Services)) delete entry.resolver;
    m_Services.clear();
    delete m_Browser;
    m_Browser = nullptr;
    delete m_Cache;
    delete m_Context;
    m_Context = nullptr;
    m_Server = nullptr;
    m_Cache = nullptr;
}

void PhoneMdns::update(const QMdnsEngine::Service& service)
{
    const auto name = QString::fromUtf8(service.name());
    if (!service.port() || service.hostname().isEmpty()) return;
    auto it = m_Services.find(name);
    if (it != m_Services.end()) {
        if (it->hostname == service.hostname() && it->port == service.port()) return; // TXT-only update
        delete it->resolver;
        m_Services.erase(it);
    }
    m_Services.insert(name, {service.hostname(), service.port(), nullptr, {}});
    // Browser caches addresses after emitting serviceAdded. Seed a separate
    // resolver cache on the next event turn: sharing one would let Resolver's
    // record invalidation remove the Browser's freshly cached PTR/SRV records.
    QTimer::singleShot(0, m_Context, [this, name, hostname = service.hostname(), port = service.port()] {
        auto it = m_Services.find(name);
        if (it == m_Services.end() || it->hostname != hostname || it->port != port || it->resolver) return;
        auto cache = new QMdnsEngine::Cache;
        QList<QMdnsEngine::Record> records;
        m_Cache->lookupRecords(hostname, QMdnsEngine::A, records);
        m_Cache->lookupRecords(hostname, QMdnsEngine::AAAA, records);
        for (const auto& record : records) cache->addRecord(record);
        auto resolver = new QMdnsEngine::Resolver(m_Server, hostname, cache, m_Context);
        cache->setParent(resolver);
        it->resolver = resolver;
        connect(resolver, &QMdnsEngine::Resolver::resolved, this, [this, name, port](const QHostAddress& address) {
            const auto endpoint = PhoneBackend::wirelessEndpoint(address, port);
            auto& entry = m_Services[name];
            if (endpoint.isEmpty() || entry.endpoints.contains(endpoint)) return;
            // Prefer IPv4. An IPv6 endpoint remains available as a retry alternative.
            if (address.protocol() == QAbstractSocket::IPv4Protocol) entry.endpoints.prepend(endpoint);
            else entry.endpoints.append(endpoint);
            emit servicesChanged();
        });
    });
    emit servicesChanged();
}

QVector<PhoneBackend::WirelessService> PhoneMdns::services() const
{
    QVector<PhoneBackend::WirelessService> result;
    for (auto it = m_Services.cbegin(); it != m_Services.cend(); ++it)
        if (!it->endpoints.isEmpty()) result.append({it.key(), it->endpoints});
    return result;
}
