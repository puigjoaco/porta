// The real CLI completion handler must end unattended, without a modal OK.
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
#include <QQuickStyle>
#include <QtQml>
int main(int argc,char**argv) {
    QGuiApplication app(argc,argv);QQuickStyle::setStyle("Basic");
    const auto tests=QFileInfo(QString::fromUtf8(__FILE__)).absolutePath();
    qmlRegisterSingletonType(QUrl::fromLocalFile(tests+"/qml-v3/mocks/SystemProperties.qml"),"SystemProperties",1,0,"SystemProperties");
    qmlRegisterSingletonType(QUrl("qrc:/gui/PortaTokens.qml"),"PortaTheme",1,0,"Porta");
    qmlRegisterSingletonType<QObject>("ComputerManager",1,0,"ComputerManager",[](QQmlEngine*,QJSEngine*)->QObject*{return new QObject();});
    QQmlEngine engine;QObject::connect(&engine,&QQmlEngine::quit,&app,&QCoreApplication::quit);QObject::connect(&engine,&QQmlEngine::exit,&app,&QCoreApplication::exit);
    QQmlComponent component(&engine);
    if(argc==2){QFile legacy(QString::fromLocal8Bit(argv[1]));if(!legacy.open(QIODevice::ReadOnly))return 3;component.setData(legacy.readAll(),QUrl("qrc:/gui/CliPair.qml"));}
    else component.loadUrl(QUrl("qrc:/gui/CliPair.qml"));
    QScopedPointer<QObject> page(component.create());if(!page){qWarning()<<component.errors();return 3;}
    QTimer::singleShot(0,&app,[&]{QMetaObject::invokeMethod(page.data(),"onSuccess",Q_ARG(QVariant,QVariant()));});
    QTimer::singleShot(1500,&app,[&]{app.exit(2);});
    return app.exec();
}
