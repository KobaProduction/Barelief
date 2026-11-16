#include "../ui/isolated_gui_platform.h"
#include "../support/synthetic_capture.h"
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/numeric_default_graph.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <desktop/numeric_project_document.h>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QProcess>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QFile>
#include <QtNodes/DataFlowGraphModel>
#include <stdexcept>
#include <cstdio>
#include <cstdlib>

static constexpr int spawn_timeout_ms=3000;
static constexpr int ready_timeout_ms=10000;
static constexpr int unwind_timeout_ms=6000;
static constexpr int cleanup_timeout_ms=2000;

static void require(bool b,const char*m){if(!b)throw std::runtime_error(m);}
static QByteArray read(const QString&path){QFile f(path);require(f.open(QIODevice::ReadOnly),"read shutdown file");return f.readAll();}
static void shutdown_child(char** argv) {
  require(test_fixture::isolated_gui_platform(),"isolated offscreen only");
  QByteArray path=argv[2];char name[]="shutdown-child",option[]="--config";char* args[]{name,option,path.data(),nullptr};int count=3;
  QElapsedTimer unwind;
  try{CoreApplication app(count,args,test_fixture::synthetic_capture_factory(false));
   MainWindow* window=nullptr;const auto topLevels=QApplication::topLevelWidgets();for(auto*w:topLevels)if(auto* m=qobject_cast<MainWindow*>(w))window=m;
   require(window,"shutdown window");window->show();QCoreApplication::processEvents();
   app._ctx.file_configs.ui.language="en";
   app._ctx.data_flow_graph->setNodeData(1,QtNodes::NodeRole::Position,QPointF(731,47));
   app._ctx.editor_draft_modified=true;
   unwind.start();std::puts("BARELIEF_SHUTDOWN_READY");std::fflush(stdout);
   throw std::runtime_error("intentional shutdown unwind");
  }catch(const std::runtime_error&e){require(QByteArray(e.what())=="intentional shutdown unwind","unexpected child error");}
  require(unwind.elapsed()<=unwind_timeout_ms,"shutdown child unwind exceeded six seconds");
  std::fprintf(stderr,"shutdown child mode=%s unwind_ms=%lld\n",argv[3],static_cast<long long>(unwind.elapsed()));
}
static bool wait_shutdown_ready(QProcess& child,QByteArray& output) {
 QElapsedTimer elapsed;
 elapsed.start();
 for(;;) {
  output+=child.readAllStandardOutput();
  if(output.contains("BARELIEF_SHUTDOWN_READY"))return true;
  const int remaining=ready_timeout_ms-int(elapsed.elapsed());
  if(remaining<=0 || !child.waitForReadyRead(remaining))break;
 }
 output+=child.readAllStandardOutput();
 return output.contains("BARELIEF_SHUTDOWN_READY");
}
static void report_phase(const QString& mode,const char* phase) {
 std::fprintf(stderr,"shutdown mode=%s phase=%s\n",qPrintable(mode),phase);
 std::fflush(stderr);
}
static void report_child_output(const char* stream,const QByteArray& output) {
 std::fprintf(stderr,"shutdown child %s (%lld bytes)\n",stream,static_cast<long long>(output.size()));
 std::fwrite(output.constData(),1,std::size_t(output.size()),stderr);
 std::fputc('\n',stderr);
 std::fflush(stderr);
}
[[noreturn]] static void child_failure(QProcess& child,const QString& mode,QByteArray output,const char* message) {
 std::fprintf(stderr,"shutdown mode=%s: %s (%s)\n",qPrintable(mode),message,qPrintable(child.errorString()));
 report_child_output("stdout",output+child.readAllStandardOutput());
 report_child_output("stderr",child.readAllStandardError());
 if(child.state()!=QProcess::NotRunning) {
  report_phase(mode,"cleanup");
  child.kill();
  if(!child.waitForFinished(cleanup_timeout_ms) && child.state()!=QProcess::NotRunning) {
   // Avoid QProcess's destructor waiting again after an unsuccessful kill.
   report_phase(mode,"cleanup-timeout");
   std::_Exit(EXIT_FAILURE);
  }
 }
 throw std::runtime_error(message);
}
static void run_shutdown_child(const QString& executable,const QString& path,const QString& mode) {
 QProcess child;
 QByteArray output;
 report_phase(mode,"spawn");
 child.start(executable,{"--child",path,mode});
 if(!child.waitForStarted(spawn_timeout_ms))child_failure(child,mode,output,"shutdown child start failed");
 report_phase(mode,"ready");
 if(!wait_shutdown_ready(child,output))child_failure(child,mode,output,"shutdown child did not report readiness");
 report_phase(mode,"unwind");
 QElapsedTimer elapsed;
 elapsed.start();
 if(child.state()!=QProcess::NotRunning && !child.waitForFinished(unwind_timeout_ms))
  child_failure(child,mode,output,"shutdown child unwind timeout");
 std::fprintf(stderr,"shutdown mode=%s unwind_ms=%lld\n",qPrintable(mode),static_cast<long long>(elapsed.elapsed()));
 if(child.exitStatus()!=QProcess::NormalExit||child.exitCode()!=0)child_failure(child,mode,output,"shutdown child failure");
}
static void persisted_shutdown(const QString& path,bool autosave,bool protectedFile,const QByteArray& original) {
  const auto saved=read(path);if(!autosave||protectedFile)require(saved==original,"disabled/protected autosave wrote on unwind");
  else{desktop::NumericProjectDocument reloaded;require(bool(desktop::read_numeric_project(saved,reloaded)),"shutdown canonical reload");desktop::NumericDraftPresentation actual;require(bool(desktop::read_numeric_presentation(reloaded,actual)),"shutdown presentation");
   QJsonObject settings;require(bool(desktop::read_numeric_application_settings(reloaded,settings)),"shutdown application settings");const auto ui=settings["ui"].toObject();require(ui["language"]=="en","pending preferences lost");require(actual.positions["1"].toObject()["x"].toDouble()==731,"pending editor position lost");require(ui["workspace"].toObject()["version"].toInt()==1&&!ui["workspace"].toObject()["ads_state"].toString().isEmpty(),"pending workspace lost");}
}
static void shutdown_scenario(const QString& executable,const QString& mode) {
  QTemporaryDir directory;
  require(directory.isValid(),"shutdown isolation");
  const bool autosave=mode!="disabled",protectedFile=mode=="protected";
  desktop::NumericDraftPresentation presentation;presentation.application_settings={{"ui",QJsonObject{{"language","ru"},{"autosave_enabled",autosave},{"pipeline_auto_apply",false}}}};
  desktop::NumericProjectDocument source;require(bool(desktop::create_numeric_project(numeric_default_graph(),presentation,source)),"shutdown project");
  const auto path=directory.filePath(mode+".json");require(bool(desktop::save_numeric_project(source,path)),"save shutdown fixture");
  if(protectedFile){auto object=QJsonDocument::fromJson(read(path)).object();object["schema_version"]=99;const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);QFile f(path);require(f.open(QIODevice::WriteOnly),"future fixture");require(f.write(bytes)==bytes.size(),"write future fixture");}
  const auto original=read(path);run_shutdown_child(executable,path,mode);
  persisted_shutdown(path,autosave,protectedFile,original);
  std::printf("shutdown mode=%s exception unwind and persistence PASS\n",qPrintable(mode));
}
int main(int argc,char**argv){try{
 if(argc==4&&QByteArray(argv[1])=="--child") {
  shutdown_child(argv);
  return 0;
 }
 QCoreApplication parent(argc,argv);
 const QStringList modes{"enabled","disabled","protected"};
 if(argc==1) {
  for(const auto& mode:modes)shutdown_scenario(parent.applicationFilePath(),mode);
 } else {
  const auto option=QString::fromLocal8Bit(argv[1]);
  const auto mode=option.mid(2);
  require(argc==2 && option.startsWith("--") && modes.contains(mode),"Select --enabled, --disabled, or --protected");
  shutdown_scenario(parent.applicationFilePath(),mode);
 }
 return 0;
}catch(const std::exception&e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
