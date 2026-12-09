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
#include <QAbstractListModel>
#include <QTimer>
class MockPairingModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int cancellations MEMBER cancellations NOTIFY changed)
    Q_PROPERTY(int pairedRow MEMBER pairedRow NOTIFY changed)
    Q_PROPERTY(int networkTests MEMBER networkTests NOTIFY changed)
    Q_PROPERTY(QStringList uuids MEMBER uuids NOTIFY changed)
    Q_PROPERTY(QVariantList fixtureRows READ fixtureRows WRITE setFixtureRows NOTIFY changed)
public:
    using QAbstractListModel::QAbstractListModel;
    int cancellations=0, pairedRow=-1, networkTests=0;
    QStringList uuids={"peer"};
    QVariantList fixtureRows() const {return m_FixtureRows;}
    void setFixtureRows(const QVariantList& rows) {
        beginResetModel();
        m_FixtureRows=rows;
        uuids.clear();
        for(const auto& row:rows) uuids.append(row.toMap().value("uuid").toString());
        endResetModel();
        emit changed();
    }
    int rowCount(const QModelIndex& = {}) const override {return m_FixtureRows.size();}
    QHash<int,QByteArray> roleNames() const override {
        return {{Qt::UserRole,"name"},{Qt::UserRole+1,"online"},{Qt::UserRole+2,"paired"},
                {Qt::UserRole+3,"statusUnknown"},{Qt::UserRole+4,"wakeable"},{Qt::UserRole+5,"serverSupported"},
                {Qt::UserRole+6,"uuid"},{Qt::UserRole+7,"waking"},{Qt::UserRole+8,"route"},
                {Qt::UserRole+9,"lastUsed"},{Qt::UserRole+10,"detailsMap"}};
    }
    QVariant data(const QModelIndex& index,int role) const override {
        return m_FixtureRows.value(index.row()).toMap().value(QString::fromUtf8(roleNames().value(role)));
    }
    Q_INVOKABLE void initialize(QVariant) {}
    Q_INVOKABLE void refreshLastUsed() {}
    Q_INVOKABLE int indexOfUuid(QString uuid) {return uuids.indexOf(uuid);}
    Q_INVOKABLE void pairComputer(int row,QString) {pairedRow=row;emit changed();}
    Q_INVOKABLE void cancelPairing(QString) {++cancellations;emit changed();}
    Q_INVOKABLE QString generatePinString() {return "1234";}
    Q_INVOKABLE void testConnectionForComputer(int) {++networkTests;emit changed();}
    Q_INVOKABLE void quitRunningApp(QString) {}
signals:
    void pairingResult(QString uuid,int result);
    void connectionTestCompleted(int result,QString blockedPorts);
    void wakeTimedOut(QString name);
    void changed();
private:
    QVariantList m_FixtureRows;
};
class MockPairingManager : public QObject {
    Q_OBJECT
public:
    enum Result {PR_PAIRED, PR_PIN_WRONG, PR_BUSY};
    Q_ENUM(Result)
    Q_INVOKABLE void startPolling() {}
    Q_INVOKABLE void stopPollingAsync() {}
signals:
    void quitAppCompleted(QVariant error);
};
class MockSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(int initializationCalls MEMBER initializationCalls NOTIFY changed)
    Q_PROPERTY(int starts MEMBER starts NOTIFY changed)
    Q_PROPERTY(int discards MEMBER discards NOTIFY changed)
    Q_PROPERTY(int initializationDelay MEMBER initializationDelay)
    Q_PROPERTY(bool initializationSuccess MEMBER initializationSuccess)
    Q_PROPERTY(QStringList launchWarnings MEMBER launchWarnings)
    Q_PROPERTY(int presentationDelay MEMBER presentationDelay)
public:
    using QObject::QObject;
    enum Failure {FK_NO_RESPONSE=1,FK_REVOKED,FK_OTHER};
    Q_ENUM(Failure)
    int initializationCalls=0,starts=0,discards=0,initializationDelay=30,presentationDelay=0;
    bool initializationSuccess=true;
    QStringList launchWarnings;
    Q_INVOKABLE void initializeAsync(QVariant) {
        ++initializationCalls;emit changed();
        // Deliberately emit a late completion even after discard, to exercise the UI guard.
        QTimer::singleShot(initializationDelay,this,[this]{emit initializationFinished(initializationSuccess);});
    }
    Q_INVOKABLE void start() {++starts;emit changed();}
    Q_INVOKABLE void discard() {++discards;emit changed();}
    Q_INVOKABLE void interrupt() {emit sessionFinished(0);}
signals:
    void initializationFinished(bool success);
    void stageStarting(QString stage);
    void stageFailed(QString stage,int code,QString ports);
    void launchFailure(int kind,QString detail);
    void connectionStarted();
    void displayLaunchError(QString text);
    void quitStarting();
    void sessionFinished(int result);
    void readyForDeletion();
    void changed();
};
class MockAppModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int initializedRow MEMBER initializedRow NOTIFY changed)
    Q_PROPERTY(int desktopId MEMBER desktopId NOTIFY changed)
    Q_PROPERTY(int hiddenRow MEMBER hiddenRow NOTIFY changed)
    Q_PROPERTY(bool hiddenValue MEMBER hiddenValue NOTIFY changed)
public:
    static int alive;
    explicit MockAppModel(QObject* parent=nullptr):QAbstractListModel(parent){++alive;}
    ~MockAppModel() override {--alive;}
    int initializedRow=-1,desktopId=0,hiddenRow=-1;
    bool hiddenValue=false;
    int rowCount(const QModelIndex& = {}) const override {return 1;}
    QHash<int,QByteArray> roleNames() const override {
        return {{Qt::UserRole,"name"},{Qt::UserRole+1,"hidden"},{Qt::UserRole+2,"running"},
                {Qt::UserRole+3,"boxart"},{Qt::UserRole+4,"appid"},{Qt::UserRole+5,"directLaunch"}};
    }
    QVariant data(const QModelIndex&,int role) const override {
        if(role==Qt::UserRole)return "App";
        if(role==Qt::UserRole+3)return "";
        if(role==Qt::UserRole+4)return 1;
        return false;
    }
    Q_INVOKABLE int liveInstances() {return alive;}
    Q_INVOKABLE void initialize(QVariant,int row,bool) {initializedRow=row;emit changed();}
    Q_INVOKABLE int getDesktopAppId() {return desktopId;}
    Q_INVOKABLE int getRunningAppId() {return 0;}
    Q_INVOKABLE QString getRunningAppName() {return {};}
    Q_INVOKABLE MockSession* createDesktopSession() {return new MockSession;}
    Q_INVOKABLE MockSession* createSessionForApp(int) {return new MockSession;}
    Q_INVOKABLE void quitRunningApp() {}
    Q_INVOKABLE void setAppHidden(int row,bool value) {hiddenRow=row;hiddenValue=value;emit changed();}
signals:
    void computerLost();
    void changed();
};
int MockAppModel::alive=0;
class Setup : public QObject {
    Q_OBJECT
    QTemporaryDir config;
public slots:
    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->rootContext()->setContextProperty("testQmlEngine",engine);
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
            const auto generic=PortaOverlay::renderCaptureChip(width,1,0,3,"torre",false);
            const auto blocked=PortaOverlay::renderCaptureChip(width,1,0,7,"torre",false);
            const auto ready=PortaOverlay::renderCaptureChip(width,1,0,8,"torre",false);
            const auto userBlocked=PortaOverlay::renderCaptureChip(width,1,0,9,"torre",false);
            if(generic.isNull() || blocked.isNull() || generic==blocked) qFatal("Camera warning raster regression");
            if(ready.isNull() || userBlocked.isNull() || ready==userBlocked) qFatal("Camera shortcut raster regression");
            ready.save(capture+"/camera-ready-"+QString::number(width)+".png");
            userBlocked.save(capture+"/camera-blocked-"+QString::number(width)+".png");
            generic.save(capture+"/camera-off-"+QString::number(width)+".png");
            blocked.save(capture+"/camera-fn-f11-"+QString::number(width)+".png");

            QImage canvas(width,width==1280?800:880,QImage::Format_ARGB32_Premultiplied);canvas.fill(QColor("#10121A"));
            QPainter painter(&canvas);int y=100;
            const int states[][2]={{1,1},{2,2},{0,2},{2,3},{4,4},{6,2}};
            for(int i=0;i<6;i++){const auto chip=PortaOverlay::renderCaptureChip(width,1,states[i][0],states[i][1],"torre",i==0);painter.drawImage(0,y,chip);y+=width==1280?80:105;}
            painter.end();canvas.save(capture+"/chips-dark-"+(width==1280?"desktop":"narrow")+".png");
        }
    }
    void applicationAvailable() {
        qmlRegisterType<MockPairingModel>("ComputerModel",1,0,"ComputerModel");
        qmlRegisterSingletonType<MockPairingManager>("ComputerManager",1,0,"ComputerManager",[](QQmlEngine*,QJSEngine*){return new MockPairingManager;});
        qmlRegisterType<MockSession>("Session",1,0,"Session");
        qmlRegisterType<MockAppModel>("AppModel",1,0,"AppModel");
        QCoreApplication::setOrganizationName("PortaTests");
        QCoreApplication::setApplicationName("Redesign");
        qputenv("XDG_CONFIG_HOME",config.path().toUtf8());
        const auto sourceDir=QFileInfo(QString::fromUtf8(__FILE__)).absolutePath();
        QFontDatabase::addApplicationFont(":/res/porta/Inter.ttf");
        auto* spanish=new QTranslator(qApp);
        if(spanish->load(sourceDir+"/../app/languages/qml_es.qm")) qApp->installTranslator(spanish);
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/SystemProperties.qml"),"SystemProperties",1,0,"SystemProperties");
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/StreamingPreferences.qml"),"StreamingPreferences",1,0,"StreamingPreferences");
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/SdlGamepadKeyNavigation.qml"),"SdlGamepadKeyNavigation",1,0,"SdlGamepadKeyNavigation");
        qmlRegisterSingletonType(QUrl::fromLocalFile(sourceDir+"/qml-v3/mocks/PhoneManager.qml"),"PhoneManager",1,0,"PhoneManager");
        qmlRegisterSingletonType(QUrl("qrc:/gui/PortaTokens.qml"),"PortaTheme",1,0,"Porta");
    }
};
QUICK_TEST_MAIN_WITH_SETUP(porta_redesign,Setup)
#include "qml_v3_test.moc"
