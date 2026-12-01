#include "../app/backend/nvhttp.h"
#include "../app/backend/nvpairingmanager.h"
#include "../app/backend/nvcomputer.h"
#include "../app/backend/computermanager.h"
#include <QThreadPool>
#include <QEventLoop>
#include <QCoreApplication>
#include <QAtomicInt>
#include <QSettings>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <cassert>
#include <iostream>
QAtomicInt g_AsyncLoggingEnabled;
int main(int argc,char**argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir directory;assert(directory.isValid());
    QCoreApplication::setOrganizationName("PortaTest");QCoreApplication::setApplicationName("PairCancellation");
    QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.path());
    QTcpServer server;assert(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server,&QTcpServer::newConnection,&server,[&]{auto* socket=server.nextPendingConnection();socket->setParent(&server);});
    NvHTTP http(NvAddress("127.0.0.1",server.serverPort()),443,{},true);
    auto cancelled=std::make_shared<std::atomic_bool>(false);http.setCancellation(cancelled);
    QTimer::singleShot(100,&app,[cancelled]{cancelled->store(true);});
    QElapsedTimer elapsed;elapsed.start();bool aborted=false;
    try {http.openConnectionToString(http.m_BaseUrlHttp,"pair",QString(),120000,NvHTTP::NVLL_NONE);}
    catch(const QtNetworkReplyException&){aborted=true;}
    assert(aborted);assert(elapsed.elapsed()<1500);
    QObject::connect(&http,&NvHTTP::requestStarted,&app,[](QNetworkReply* reply){reply->abort();});
    cancelled->store(false);elapsed.restart();aborted=false;
    try {http.openConnectionToString(http.m_BaseUrlHttp,"pair",QString(),120000,NvHTTP::NVLL_NONE);}
    catch(const QtNetworkReplyException&){aborted=true;}
    assert(aborted);assert(elapsed.elapsed()<500);
    QTcpServer host;assert(host.listen(QHostAddress::LocalHost));
    QString registeredSalt;
    int registrations=0, conflicts=0, cancellations=0;
    bool delayedCleanup=false;
    QObject::connect(&host,&QTcpServer::newConnection,&host,[&]{
        while(host.hasPendingConnections()) {
            auto* socket=host.nextPendingConnection();socket->setParent(&host);
            QObject::connect(socket,&QTcpSocket::readyRead,socket,[&,socket]{
                auto data=socket->property("request").toByteArray()+socket->readAll();
                socket->setProperty("request",data);
                if(!data.contains("\r\n\r\n"))return;
                socket->disconnect(socket,&QTcpSocket::readyRead,nullptr,nullptr);
                QUrlQuery query(QUrl::fromEncoded(data.split(' ').value(1)));
                const auto salt=query.queryItemValue("salt");
                const auto phrase=query.queryItemValue("phrase");
                int status=200;
                if(phrase=="getservercert") {
                    if(!registeredSalt.isEmpty()){++conflicts;status=409;}
                    else {registeredSalt=salt;++registrations;return;}
                } else if(phrase=="cancel"&&salt==registeredSalt) {
                    if(delayedCleanup) {
                        QTimer::singleShot(200,socket,[&,socket,salt]{
                            assert(registeredSalt==salt);registeredSalt.clear();++cancellations;
                            const QByteArray body="<root status_code=\"200\"><paired>0</paired></root>";
                            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
                            socket->disconnectFromHost();
                        });
                        return;
                    }
                    registeredSalt.clear();++cancellations;
                }
                const auto body=QByteArray("<root status_code=\"")+QByteArray::number(status)+"\"><paired>0</paired></root>";
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
                socket->disconnectFromHost();
            });
        }
    });
    NvComputer computer;computer.activeAddress=NvAddress("127.0.0.1",host.serverPort());computer.activeHttpsPort=443;computer.isNvidiaServerSoftware=false;
    for(int attempt=0;attempt<2;++attempt) {
        auto token=std::make_shared<std::atomic_bool>(false);
        QTimer::singleShot(100,&app,[token]{token->store(true);});
        elapsed.restart();
        {NvPairingManager pairing(&computer,token);QSslCertificate cert;try{pairing.pair("7.1.0.0","1234",cert);}catch(const QtNetworkReplyException&){} }
        assert(elapsed.elapsed()<2000);assert(registeredSalt.isEmpty());
    }
    assert(registrations==2&&conflicts==0&&cancellations==2);
    // A timeout/transport abort without a cancellation token must also cancel
    // the exact salt, so the next getservercert is admitted immediately.
    for (int attempt = 0; attempt < 2; ++attempt) {
        elapsed.restart();
        {
            NvPairingManager pairing(&computer);
            QObject::connect(&pairing.m_Http, &NvHTTP::requestStarted, &app, [](QNetworkReply* reply) {
                if (QUrlQuery(reply->url()).queryItemValue("phrase") == "getservercert")
                    QTimer::singleShot(100, reply, &QNetworkReply::abort);
            });
            QSslCertificate cert;
            try { pairing.pair("7.1.0.0", "1234", cert); }
            catch (const QtNetworkReplyException&) {}
        }
        assert(elapsed.elapsed() < 2000);
        assert(registeredSalt.isEmpty());
    }
    assert(registrations == 4 && conflicts == 0 && cancellations == 4);
    // Exercise the UI-facing owner: retry is requested before cancellation HTTP
    // cleanup finishes, rather than constructing a second manager afterwards.
    delayedCleanup=true;computer.uuid="cancel-retry";computer.appVersion="7.1.0.0";
    ComputerManager manager(nullptr);
    int staleResults=0;
    QObject::connect(&manager,&ComputerManager::pairingResult,&app,[&](NvComputer*,int){++staleResults;});
    auto until=[&](auto condition){
        QElapsedTimer deadline;deadline.start();
        while(!condition()&&deadline.elapsed()<5000) { QCoreApplication::processEvents(QEventLoop::AllEvents, 10); QThread::msleep(5); };
        assert(condition());
    };
    manager.pairHost(&computer,"1234");until([&]{return registrations==5;});
    manager.cancelPairing(computer.uuid);
    manager.pairHost(&computer,"1234"); // Same event-loop turn as Cancel.
    assert(staleResults==0);
    until([&]{return registrations==6;});
    assert(conflicts==0&&cancellations==5&&staleResults==0);
    manager.cancelPairing(computer.uuid);
    until([&]{return manager.m_PairCancellation.isEmpty();});
    QThreadPool::globalInstance()->waitForDone();
    assert(cancellations==6&&registeredSalt.isEmpty()&&staleResults==0);
    std::cout<<"Pair request cancellation and synchronous completion return promptly\n";
}
