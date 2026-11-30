#include <QtQuickTest/quicktest.h>
#include <QQmlEngine>
#include <QFontDatabase>
#include <QTranslator>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QSettings>
#include <QPainter>
#include "../app/streaming/video/portaoverlay.h"
#include <QQmlContext>
#include <QtQml>
class MockPairingModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(int cancellations MEMBER cancellations NOTIFY changed)
public:
    using QObject::QObject;
    int cancellations=0;
    Q_INVOKABLE void pairComputer(int,QString) {}
    Q_INVOKABLE void cancelPairing(QString) {++cancellations;emit changed();}
    Q_INVOKABLE QString generatePinString() {return "1234";}
signals:
    void pairingResult(QString uuid,int result);
    void changed();
};
class MockPairingManager : public QObject {
    Q_OBJECT
public:
    enum Result {PR_PAIRED, PR_PIN_WRONG, PR_BUSY};
    Q_ENUM(Result)
};
class Setup : public QObject {
    Q_OBJECT
    QTemporaryDir config;
public slots:
    void qmlEngineAvailable(QQmlEngine* engine) {
        auto capture=qEnvironmentVariable("PORTA_CAPTURE_DIR");
        if(capture.isEmpty()) capture=QDir::tempPath()+"/porta-qml-v3";
        QDir().mkpath(capture);
        engine->rootContext()->setContextProperty("captureDirectory",capture);
        auto frame=[](unsigned now,bool muted=false,bool reduced=false,bool busy=false){return PortaOverlay::captureAnimationFrame(now,1000,6000,muted,reduced,busy);};
        if(frame(1000).opacity!=0 || (frame(1175).opacity<=0.5 || frame(1175).opacity>=1) || frame(1350).opacity!=1 ||
           frame(1350).nextTick!=4650 || (frame(6200).opacity<=0 || frame(6200).opacity>=0.5) || frame(6400).visible ||
           frame(6000,false,true).visible || !frame(9999,true).visible || frame(1500,false,false,true).nextTick!=30)
            qFatal("Capture timer lifecycle regression");
        const auto frame0=PortaOverlay::renderCaptureChip(1280,1,1,1,"Peer",true,1,0);
        const auto frame90=PortaOverlay::renderCaptureChip(1280,1,1,1,"Peer",true,1,90);
        const auto faded=PortaOverlay::renderCaptureChip(1280,1,1,1,"Peer",true,0.25,0);
        if(frame0==frame90 || frame0==faded) qFatal("Capture spinner/fade raster regression");
        for(int width : {1280,420}) {
            QImage canvas(width,width==1280?800:880,QImage::Format_ARGB32_Premultiplied);canvas.fill(QColor("#10121A"));
            QPainter painter(&canvas);int y=100;
            const int states[][2]={{1,1},{2,2},{0,2},{2,3},{4,4},{6,2}};
            for(int i=0;i<6;i++){const auto chip=PortaOverlay::renderCaptureChip(width,1,states[i][0],states[i][1],"torre",i==0);painter.drawImage(0,y,chip);y+=width==1280?80:105;}
            painter.end();canvas.save(capture+"/chips-dark-"+(width==1280?"desktop":"narrow")+".png");
        }
    }
    void applicationAvailable() {
        qmlRegisterType<MockPairingModel>("ComputerModel",1,0,"ComputerModel");
        qmlRegisterUncreatableType<MockPairingManager>("ComputerManager",1,0,"ComputerManager","Test enum");
        QCoreApplication::setOrganizationName("PortaTests");
        QCoreApplication::setApplicationName("Redesign");
        qputenv("XDG_CONFIG_HOME",config.path().toUtf8());
        const auto sourceDir=QFileInfo(QString::fromUtf8(__FILE__)).absolutePath();
        QFontDatabase::addApplicationFont(":/res/porta/Inter.ttf");
        auto* spanish=new QTranslator(qApp);
        if(spanish->load(sourceDir+"/../app/languages/qml_es.qm")) qApp->installTranslator(spanish);
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/SystemProperties.qml"),"SystemProperties",1,0,"SystemProperties");
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/StreamingPreferences.qml"),"StreamingPreferences",1,0,"StreamingPreferences");
        qmlRegisterSingletonType(QUrl("qrc:/gui/PortaTokens.qml"),"PortaTheme",1,0,"Porta");
    }
};
QUICK_TEST_MAIN_WITH_SETUP(porta_redesign,Setup)
#include "qml_v3_test.moc"
