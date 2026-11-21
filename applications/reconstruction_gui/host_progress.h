#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <QUuid>
#include <algorithm>

// A read-only summary. Never include backend command lines, paths or log text.
class HostProgress {
public:
    enum class Stage { Capturing, Reconstructing, Registering };

    void begin(const QString& name,const QString& stage,qint64 now=QDateTime::currentMSecsSinceEpoch()) {
        id_=QUuid::createUuid().toString(QUuid::WithoutBraces); name_=name;
        state_=QStringLiteral("running"); stage_=stage; detail_.clear(); warning_=false;
        started_=now; finished_=0; completed_=total_=current_=0;
        stagesConfigured_=false;
        capturing_=reconstructing_=registering_=StageState{QStringLiteral("not_applicable"),0,0,0};
        if(StageState* current=stageForName(stage)) current->status=QStringLiteral("running");
    }
    bool active() const { return state_==QStringLiteral("running") || state_==QStringLiteral("stopping"); }
    void setStage(const QString& stage) { if(active()) stage_=stage; }
    void stopping() { if(active()) state_=QStringLiteral("stopping"); }
    void configureStages(int captureTotal,int reconstructTotal,int registerTotal) {
        if(!active()) return;
        stagesConfigured_=true;
        const auto initStage=[this](StageState& target,const QString& key,int total) {
            target.total=std::max(0,total); target.completed=0; target.current=0;
            target.status=target.total==0 ? QStringLiteral("not_applicable") :
                (stage_==key ? QStringLiteral("running") : QStringLiteral("waiting"));
        };
        initStage(capturing_,QStringLiteral("capturing"),captureTotal);
        initStage(reconstructing_,QStringLiteral("reconstructing"),reconstructTotal);
        initStage(registering_,QStringLiteral("registering"),registerTotal);
    }
    void updateStage(Stage which,const QString& status,int completed,int total,int current) {
        if(!active()) return;
        if(status!=QStringLiteral("waiting") && status!=QStringLiteral("running") &&
           status!=QStringLiteral("completed") && status!=QStringLiteral("stopped") &&
           status!=QStringLiteral("failed") && status!=QStringLiteral("not_applicable"))
            return;
        StageState& target=stageRef(which);
        target.total=std::max(0,total);
        target.completed=target.total ? std::clamp(completed,0,target.total) : 0;
        target.current=target.total ? std::clamp(current,0,target.total) : 0;
        target.status=status;
    }
    void updateCounts(int completed,int total,int current) {
        if(!active()) return;
        total_=std::max(0,total); completed_=total_ ? std::clamp(completed,0,total_) : 0;
        current_=total_ ? std::clamp(current,0,total_) : 0;
        if(!stagesConfigured_) {
            if(StageState* target=stageForName(stage_)) {
                target->total=total_; target->completed=completed_; target->current=current_;
                target->status=QStringLiteral("running");
            }
        }
    }
    void finish(const QString& state,const QString& detail={},bool warning=false,qint64 now=QDateTime::currentMSecsSinceEpoch(),bool completeStages=true) {
        if(!active()) return;
        state_=state; finished_=now; detail_=detail; warning_=warning;
        if(state==QStringLiteral("completed")) completed_=total_;
        const auto finishStage=[&](StageState& s) {
            if(s.status==QStringLiteral("idle") || s.status==QStringLiteral("not_applicable")) return;
            if(state==QStringLiteral("completed")) {
                if(s.status==QStringLiteral("running") || s.status==QStringLiteral("waiting")) {
                    if(completeStages) {
                        s.status=QStringLiteral("completed"); s.completed=s.total; s.current=s.total;
                    } else if(s.status==QStringLiteral("running")) {
                        s.status=QStringLiteral("completed");
                    }
                }
            } else if(state==QStringLiteral("stopped") || state==QStringLiteral("failed")) {
                if(s.status==QStringLiteral("running")) s.status=state;
            }
        };
        finishStage(capturing_);
        finishStage(reconstructing_);
        finishStage(registering_);
    }
    QJsonObject snapshot(qint64 now=QDateTime::currentMSecsSinceEpoch()) const {
        const bool terminal=!active() && state_!=QStringLiteral("idle");
        const bool grouped=active() && total_>0 && (stage_==QStringLiteral("capturing") || stage_==QStringLiteral("reconstructing"));
        QJsonValue percent=QJsonValue::Null;
        if(state_==QStringLiteral("completed")) percent=100;
        else if(grouped) percent=int(qint64(completed_)*100/total_);
        const qint64 elapsed=started_ ? std::max<qint64>(0,((terminal ? finished_ : now)-started_)/1000) : 0;
        auto stageJson=[](const StageState& s) -> QJsonObject {
            QJsonValue pct=QJsonValue::Null;
            if(s.status!=QStringLiteral("idle") && s.status!=QStringLiteral("not_applicable") && s.total>0)
                pct=int(qint64(s.completed)*100/s.total);
            return {{QStringLiteral("status"),s.status},{QStringLiteral("completed"),s.completed},
                {QStringLiteral("total"),s.total},{QStringLiteral("current"),s.current},
                {QStringLiteral("percent"),pct}};
        };
        const QJsonObject stages{
            {QStringLiteral("capturing"),stageJson(capturing_)},
            {QStringLiteral("reconstructing"),stageJson(reconstructing_)},
            {QStringLiteral("registering"),stageJson(registering_)}
        };
        return {{"version",1},{"task_id",id_},{"task_name",name_},{"state",state_},{"stage",stage_},
            {"completed_groups",completed_},{"total_groups",total_},{"current_group",current_},
            {"progress_percent",percent},{"elapsed_seconds",elapsed},{"updated_at_ms",now},
            {"detail",detail_},{"warning",warning_},{"stages",stages}};
    }
private:
    struct StageState {
        QString status=QStringLiteral("idle");
        int completed=0;
        int total=0;
        int current=0;
    };
    StageState& stageRef(Stage which) {
        switch(which) {
        case Stage::Capturing: return capturing_;
        case Stage::Reconstructing: return reconstructing_;
        case Stage::Registering: return registering_;
        }
        return reconstructing_;
    }
    StageState* stageForName(const QString& name) {
        if(name==QStringLiteral("capturing")) return &capturing_;
        if(name==QStringLiteral("reconstructing")) return &reconstructing_;
        if(name==QStringLiteral("registering")) return &registering_;
        return nullptr;
    }
    QString id_,name_,state_=QStringLiteral("idle"),stage_=QStringLiteral("idle"),detail_;
    bool warning_=false;
    bool stagesConfigured_=false;
    qint64 started_=0,finished_=0;
    int completed_=0,total_=0,current_=0;
    StageState capturing_,reconstructing_,registering_;
};
