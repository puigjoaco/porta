#include "hostcontroller.h"
#include "localroleguard.h"
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

HostController::HostController(QObject* parent) : QObject(parent) {
    m_Poll.setInterval(2000);
    m_QueryDeadline.setSingleShot(true);
    m_ActionDeadline.setSingleShot(true);
    m_DisconnectDeadline.setSingleShot(true);
    connect(&m_DisconnectDeadline, &QTimer::timeout, &m_Disconnect, &QProcess::kill);
    connect(&m_Poll, &QTimer::timeout, this, &HostController::refresh);
    connect(&m_QueryDeadline, &QTimer::timeout, &m_Query, &QProcess::kill);
    connect(&m_ActionDeadline, &QTimer::timeout, &m_Action, &QProcess::kill);
    connect(&m_Query,&QProcess::errorOccurred,this,[this](QProcess::ProcessError){m_QueryDeadline.stop();m_Status.clear();emit changed();});
    connect(&m_Query, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, [this](int code,QProcess::ExitStatus exit) {
        m_QueryDeadline.stop();
        const auto doc=QJsonDocument::fromJson(m_Query.readAllStandardOutput());
        if(code==0 && exit==QProcess::NormalExit && doc.isObject()) m_Status=doc.object().toVariantMap();
        else m_Status.clear(); // Unknown never masquerades as a valid inactive host.
        emit changed();
    });
    connect(&m_Action, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, [this](int code,QProcess::ExitStatus exit) {
        m_ActionDeadline.stop();
        const auto result=QJsonDocument::fromJson(m_Action.readAllStandardOutput()).object();
        const bool success=code==0 && exit==QProcess::NormalExit && result.value("ok").toBool(m_CurrentAction=="enable" || m_CurrentAction=="disable");
        m_ErrorCode=result.value("error").toString();
        if(!success) m_Error=result.value("error").toString()=="rate_limited" ? tr("Too many attempts. Wait a minute and try again.") : tr("The host action could not be completed. Try again.");
        emit changed();
        emit actionFinished(m_CurrentAction,success);
        refresh();
    });
    connect(&m_Action,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){if(error!=QProcess::FailedToStart)return;m_ActionDeadline.stop();m_Error=tr("Could not start the hosting controller.");emit changed();emit actionFinished(m_CurrentAction,false);});
    connect(&m_Disconnect, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, [this](int code,QProcess::ExitStatus exit) {
        m_DisconnectDeadline.stop();
        const auto result=QJsonDocument::fromJson(m_Disconnect.readAllStandardOutput()).object();
        const bool success=code==0 && exit==QProcess::NormalExit && result.value("ok").toBool();
        if(!success) m_Error=tr("The session could not be disconnected. Try again.");
        emit changed();
        emit actionFinished("session.end",success);
        refresh();
    });
    connect(&m_Disconnect,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error!=QProcess::FailedToStart)return;
        m_DisconnectDeadline.stop();m_Error=tr("Could not start the hosting controller.");
        emit changed();emit actionFinished("session.end",false);
    });
}
HostController::~HostController() {
    m_Poll.stop(); m_QueryDeadline.stop(); m_ActionDeadline.stop(); m_DisconnectDeadline.stop();
    // QProcess emits finished during destruction. Disconnect before properties
    // captured by the callbacks are destroyed, including an outstanding refresh.
    m_Query.disconnect(this); m_Action.disconnect(this); m_Disconnect.disconnect(this);
    for(auto* process : {&m_Query,&m_Action,&m_Disconnect}) {
        if(process->state()!=QProcess::NotRunning) { process->kill(); process->waitForFinished(500); }
    }
}
void HostController::startMonitoring() { m_Poll.start(); refresh(); }
void HostController::stopMonitoring() { m_Poll.stop(); }
void HostController::refresh() {
    if(m_Query.state()!=QProcess::NotRunning) return;
    const auto program=QStandardPaths::findExecutable("porta-hostctl");
    if(program.isEmpty()) { m_Status.clear(); emit changed(); return; }
    m_Query.start(program,{"status","--json"}); m_QueryDeadline.start(1800);
}
void HostController::setEnabled(bool on) { runAction({on?"enable":"disable","--json"}); }
void HostController::runAction(const QStringList& arguments, const QByteArray& input) {
    if(pending()) return;
    const auto program=QStandardPaths::findExecutable("porta-hostctl");
    m_CurrentAction=arguments.first();
    if(arguments.size()>1 && arguments[1]!="--json") m_CurrentAction+="."+arguments[1];
    if(program.isEmpty()) { m_Error=tr("The Porta hosting service is not installed.");emit changed();emit actionFinished(m_CurrentAction,false);return; }
    m_Error.clear(); m_ErrorCode.clear();
    m_Action.start(program,arguments);
    if(!input.isEmpty()) m_Action.write(input);
    m_Action.closeWriteChannel();
    m_ActionDeadline.start(320000); emit changed();
}
void HostController::approvePairing(const QString& id,const QString& pin,const QString& name) {
    runAction({"pairing","approve",id,"--json"},QJsonDocument(QJsonObject{{"pin",pin},{"name",name}}).toJson(QJsonDocument::Compact));
}
void HostController::rejectPairing(const QString& id) { runAction({"pairing","reject",id,"--json"}); }
void HostController::removeClient(const QString& id) { runAction({"clients","remove",id,"--json"}); }
void HostController::disconnectClient() {
    // Session termination must stay available even during a polkit/approval action.
    if(m_Disconnect.state()!=QProcess::NotRunning) return;
    const auto program=QStandardPaths::findExecutable("porta-hostctl");
    if(program.isEmpty()) {m_Error=tr("The Porta hosting service is not installed.");emit changed();emit actionFinished("session.end",false);return;}
    m_Error.clear();m_ErrorCode.clear();
    m_Disconnect.start(program,{"session","end","--json"});
    m_Disconnect.closeWriteChannel();m_DisconnectDeadline.start(5000);emit changed();
}
bool HostController::incoming() const { return LocalRoleGuard::hostBusy(QJsonObject::fromVariantMap(m_Status)); }
QString HostController::controllerName() const {
    const auto current=m_Status.value("current_client");
    return current.metaType().id()==QMetaType::QVariantMap ? current.toMap().value("name").toString() : current.toString();
}
QString HostController::computerName() const { return QHostInfo::localHostName(); }
