#include "../app/backend/hostcontroller.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <cassert>
#include <functional>
#include <iostream>
static void until(const std::function<bool()>& condition) {
    QElapsedTimer elapsed;elapsed.start();
    while(!condition() && elapsed.elapsed()<3000) QTest::qWait(10);
    assert(condition());
}
int main(int argc,char**argv) {
    QCoreApplication application(argc,argv);
    QTemporaryDir directory;assert(directory.isValid());
    qputenv("PATH",directory.path().toUtf8());
    const auto helper=directory.filePath("porta-hostctl");
    QFile script(helper);assert(script.open(QIODevice::WriteOnly));
    // Every action is local fake state; never invokes polkit, systemctl or TCP.
    script.write(R"PY(#!/usr/bin/python3
import json,sys,pathlib,time
root=pathlib.Path(__file__).parent
id='a'*32
paired=(root/'paired').exists()
if sys.argv[1]=='status':
 print(json.dumps({'schema_version':1,'installed':True,'enabled':False,'streaming':not (root/'ended').exists(),'current_client':'Peer','local_control':True,'pairings':[] if paired else [{'id':id,'name':'Peer'}],'linked_clients':[] if (root/'removed').exists() else [{'uuid':'client','name':'Peer'}]}))
elif sys.argv[1]=='enable':
 if (root/'slow-enable').exists():
  (root/'enabling').touch()
  while not (root/'release-enable').exists():time.sleep(.01)
 sys.exit(1)
elif sys.argv[1]=='disable':print('{"ok":true}')
elif sys.argv[1:3]==['pairing','approve']:
 assert sys.argv[3]==id and sys.argv[4]=='--json' and len(sys.argv)==5
 payload=json.load(sys.stdin)
 assert payload['pin']=='1234' and payload['name']=='Peer'
 (root/'paired').touch();print('{"ok":true}')
elif sys.argv[1:3]==['pairing','reject']:
 print('{"ok":false,"error":"rate_limited"}');sys.exit(1)
elif sys.argv[1:3]==['clients','remove']:
 assert sys.argv[3]=='client';(root/'removed').touch();print('{"ok":true}')
elif sys.argv[1:3]==['session','end']:
 (root/'ended').touch();print('{"ok":true}')
else:sys.exit(2)
)PY");script.close();
    assert(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
    HostController host;QSignalSpy completed(&host,&HostController::actionFinished);
    host.refresh();until([&]{return host.installed();});
    assert(host.incoming());assert(host.controllerName()=="Peer");assert(!host.enabled());
    assert(host.localControl());assert(host.pairings().size()==1);assert(host.linkedClients().size()==1);
    host.setEnabled(true);assert(host.pending());until([&]{return !host.pending();});assert(!host.error().isEmpty());
    host.setEnabled(false);until([&]{return !host.pending();});assert(host.error().isEmpty());
    host.approvePairing(QString(32,'a'),"1234","Peer");until([&]{return host.pairings().isEmpty();});
    assert(completed.last()[0].toString()=="pairing.approve");assert(completed.last()[1].toBool());
    host.removeClient("client");until([&]{return host.linkedClients().isEmpty();});
    host.rejectPairing(QString(32,'a'));until([&]{return !host.pending();});
    assert(!completed.last()[1].toBool());assert(host.error().contains("minute"));
    host.disconnectClient();until([&]{return !host.incoming();});assert(host.error().isEmpty());
    // A waiting authorization must not swallow Desconectar.
    assert(QFile::remove(directory.filePath("ended")));
    host.refresh();until([&]{return host.incoming();});
    QFile slow(directory.filePath("slow-enable"));assert(slow.open(QIODevice::WriteOnly));slow.close();
    host.setEnabled(true);until([&]{return QFile::exists(directory.filePath("enabling"));});
    host.disconnectClient();until([&]{return !host.incoming();});
    assert(host.pending()); // Authorization is still waiting in its independent process.
    bool ended=false;
    for(const auto& result:completed) if(result[0].toString()=="session.end"&&result[1].toBool()) ended=true;
    assert(ended);
    QFile release(directory.filePath("release-enable"));assert(release.open(QIODevice::WriteOnly));release.close();
    until([&]{return !host.pending();});
    // Destruction must cancel outstanding processes without callbacks into dead fields.
    { HostController pending;pending.refresh(); }
    std::cout<<"Async fake host: status, authorization, pairing stdin, errors, remove, session end and shutdown passed\n";
}
