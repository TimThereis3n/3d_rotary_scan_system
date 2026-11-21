#include "host_progress.h"
#include <QCoreApplication>
#include <iostream>
#include <stdexcept>
namespace { void check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); } }
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        HostProgress progress;
        const auto idle=progress.snapshot(1000);
        check(idle["state"]==QStringLiteral("idle"),"initial state is idle");
        check(idle["stages"].toObject()["capturing"].toObject()["status"]==QStringLiteral("idle"),"idle stages status");
        check(idle["stages"].toObject()["capturing"].toObject()["percent"].isNull(),"idle stage percent is null");

        progress.begin(QStringLiteral("多视角重建"),QStringLiteral("reconstructing"),1000);
        progress.updateCounts(12,24,13);
        auto value=progress.snapshot(11000); const auto first=value["task_id"];
        check(value["progress_percent"].toInt()==50 && value["elapsed_seconds"].toInt()==10,"real grouped progress and elapsed time");
        check(value["stages"].toObject()["reconstructing"].toObject()["percent"].toInt()==50,"legacy updateCounts mirrors reconstructing stage");
        progress.setStage(QStringLiteral("fusing"));
        check(progress.snapshot(12000)["progress_percent"].isNull(),"fusion has no fabricated percent");
        progress.stopping(); check(progress.snapshot(12000)["state"]==QStringLiteral("stopping"),"stop request is not completion");
        progress.finish(QStringLiteral("stopped"),{},false,13000);
        check(progress.snapshot(30000)["elapsed_seconds"].toInt()==12 && progress.snapshot(30000)["completed_groups"].toInt()==12,"stopped state freezes duration and partial count");
        check(progress.snapshot(30000)["stages"].toObject()["reconstructing"].toObject()["status"]==QStringLiteral("stopped"),"stopped stage freezes");
        progress.finish(QStringLiteral("completed"));
        check(progress.snapshot()["state"]==QStringLiteral("stopped"),"late cleanup cannot turn a stopped task into success");

        progress.begin(QStringLiteral("360°并行采集、重建与配准"),QStringLiteral("capturing"),15000);
        progress.configureStages(24,24,24);
        progress.updateStage(HostProgress::Stage::Capturing,QStringLiteral("completed"),24,24,24);
        progress.updateStage(HostProgress::Stage::Reconstructing,QStringLiteral("running"),12,24,13);
        progress.updateStage(HostProgress::Stage::Registering,QStringLiteral("running"),4,24,5);
        value=progress.snapshot(18000);
        auto stages=value["stages"].toObject();
        check(stages["capturing"].toObject()["percent"].toInt()==100,"parallel capture completed");
        check(stages["reconstructing"].toObject()["percent"].toInt()==50,"parallel reconstruct 50%");
        check(stages["registering"].toObject()["percent"].toInt()==16,"parallel register 16%");
        progress.finish(QStringLiteral("failed"),{},false,19000);
        stages=progress.snapshot(20000)["stages"].toObject();
        check(stages["capturing"].toObject()["status"]==QStringLiteral("completed"),"completed stage preserved on failure");
        check(stages["reconstructing"].toObject()["status"]==QStringLiteral("failed"),"running stage marked failed");

        progress.begin(QStringLiteral("已有多视角数据重建与融合"),QStringLiteral("reconstructing"),21000);
        progress.configureStages(0,24,24);
        stages=progress.snapshot(21500)["stages"].toObject();
        check(stages["capturing"].toObject()["status"]==QStringLiteral("not_applicable"),"offline rebuild has not_applicable capture");
        check(stages["reconstructing"].toObject()["status"]==QStringLiteral("running"),"offline rebuild starts reconstructing");
        check(stages["registering"].toObject()["status"]==QStringLiteral("waiting"),"offline rebuild registration initially waiting");
        progress.updateStage(HostProgress::Stage::Reconstructing,QStringLiteral("completed"),24,24,24);
        progress.updateStage(HostProgress::Stage::Registering,QStringLiteral("running"),18,24,20);
        progress.finish(QStringLiteral("completed"),QStringLiteral("部分配准完成"),true,25000,false);
        stages=progress.snapshot(26000)["stages"].toObject();
        check(stages["registering"].toObject()["status"]==QStringLiteral("completed"),"partial completion closes active registering stage");
        check(stages["registering"].toObject()["completed"].toInt()==18 && stages["registering"].toObject()["percent"].toInt()==75,"partial completion preserves actual registered count");

        progress.begin(QStringLiteral("单视角采集与重建"),QStringLiteral("capturing"),27000);
        progress.configureStages(1,1,0);
        progress.updateStage(HostProgress::Stage::Capturing,QStringLiteral("completed"),1,1,1);
        progress.setStage(QStringLiteral("reconstructing"));
        progress.updateStage(HostProgress::Stage::Reconstructing,QStringLiteral("running"),0,1,1);
        progress.finish(QStringLiteral("completed"),{},false,29000);
        stages=progress.snapshot(30000)["stages"].toObject();
        check(stages["capturing"].toObject()["status"]==QStringLiteral("completed") &&
              stages["reconstructing"].toObject()["status"]==QStringLiteral("completed") &&
              stages["registering"].toObject()["status"]==QStringLiteral("not_applicable"),
              "single-view finish completes capture/reconstruct and keeps register not_applicable");

        progress.begin(QStringLiteral("单组重建"),QStringLiteral("reconstructing"),20000);
        check(progress.snapshot(20000)["task_id"]!=first,"new task has a new identity");
        progress.updateCounts(0,1,1); progress.setStage(QStringLiteral("cleaning"));
        check(progress.snapshot(21000)["progress_percent"].isNull(),"cleanup is explicitly indeterminate");
        progress.finish(QStringLiteral("completed"),QStringLiteral("清理未完成"),true,22000);
        value=progress.snapshot(30000);
        check(value["progress_percent"].toInt()==100 && value["warning"].toBool() && value["elapsed_seconds"].toInt()==2,"completed result and cleanup warning remain distinct");
        progress.begin(QStringLiteral("任务"),QStringLiteral("reconstructing"),40000); progress.finish(QStringLiteral("failed"),{},false,41000);
        check(progress.snapshot(50000)["state"]==QStringLiteral("failed"),"failure differs from stop/completion");
        check(!value.contains(QStringLiteral("path")) && !value.contains(QStringLiteral("log")),"summary does not export logs or paths");
        std::cout<<"Read-only host progress state checks passed.\n"; return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}
