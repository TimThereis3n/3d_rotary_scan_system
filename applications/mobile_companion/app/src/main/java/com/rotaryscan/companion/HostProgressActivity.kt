package com.rotaryscan.companion

import android.app.Activity
import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.os.Bundle
import android.os.SystemClock
import android.view.View
import android.widget.*
import com.rotaryscan.companion.Ui.insets

class HostProgressActivity:Activity() {
    private data class StageRow(val container:LinearLayout,val status:TextView,val summary:TextView,val bar:ProgressBar)

    private lateinit var repo:ModelRepository
    private lateinit var deviceName:TextView
    private lateinit var state:TextView
    private lateinit var task:TextView
    private lateinit var stagesContainer:LinearLayout
    private lateinit var capturingRow:StageRow
    private lateinit var reconstructingRow:StageRow
    private lateinit var registeringRow:StageRow
    private lateinit var elapsed:TextView
    private lateinit var detail:TextView
    private lateinit var connection:TextView
    private lateinit var action:TextView
    private var watching=false
    private val listener:()->Unit={if(!isFinishing && !isDestroyed)render(repo.hostProgressView)}
    override fun onCreate(saved:Bundle?) {
        super.onCreate(saved);repo=ModelRepository.get(this)
        val outer=Ui.column(this).apply{setBackgroundColor(Ui.paper)}
        val root=Ui.column(this).apply{setPadding(d(20),d(12),d(20),d(20))}
        outer.addView(root,LinearLayout.LayoutParams(-1,-1))
        root.addView(Ui.link(this,"‹ 返回"){finish()}.apply{tag="host_progress_back"})
        root.addView(Ui.text(this,"重建进度",26f,Ui.ink,true),Ui.margin(this,top=18))
        deviceName=Ui.text(this,"",13f,Ui.muted);root.addView(deviceName,Ui.margin(this,top=6))
        val scroll=ScrollView(this).apply{isFillViewport=true}
        val body=Ui.column(this);scroll.addView(body);root.addView(scroll,LinearLayout.LayoutParams(-1,0,1f))
        val card=Ui.column(this).apply{background=Ui.background(android.graphics.Color.WHITE,d(18));setPadding(d(22),d(22),d(22),d(22))}
        state=Ui.text(this,"",23f,Ui.ink,true).apply{tag="host_progress_state"};card.addView(state)
        task=Ui.text(this,"",14f,Ui.muted);card.addView(task,Ui.margin(this,top=8))
        stagesContainer=Ui.column(this).apply{tag="host_progress_stages"}
        capturingRow=buildStageRow("采集","capturing",topSpacing=0)
        reconstructingRow=buildStageRow("重建","reconstructing",topSpacing=16)
        registeringRow=buildStageRow("配准","registering",topSpacing=16)
        stagesContainer.addView(capturingRow.container)
        stagesContainer.addView(reconstructingRow.container)
        stagesContainer.addView(registeringRow.container)
        card.addView(stagesContainer,Ui.margin(this,top=20))
        elapsed=Ui.text(this,"",14f,Ui.muted).apply{tag="host_progress_elapsed"};card.addView(elapsed,Ui.margin(this,top=18))
        detail=Ui.text(this,"",13f,Ui.muted).apply{tag="host_progress_detail"};card.addView(detail,Ui.margin(this,top=12))
        body.addView(card,Ui.margin(this,top=28))
        connection=Ui.text(this,"",12f,Ui.muted).apply{tag="host_progress_connection"};body.addView(connection,Ui.margin(this,top=16))
        action=Ui.button(this,"连接设备",false){
            if(repo.device!=null && repo.connectionState==ConnectionState.CONNECTED){repo.startHostProgress();watching=true}
            else {startActivity(Intent(this,MainActivity::class.java).putExtra("open_connection",true));finish()}
        }.apply{tag="host_progress_action"};body.addView(action,Ui.margin(this,top=16))
        setContentView(outer);insets(outer)
    }
    private fun buildStageRow(title:String,key:String,topSpacing:Int):StageRow {
        val rowContainer=Ui.column(this).apply{
            layoutParams=Ui.margin(this@HostProgressActivity,top=topSpacing)
            tag="host_progress_stage_$key"
        }
        val header=Ui.row(this)
        val left=Ui.row(this).apply{
            addView(Ui.text(this@HostProgressActivity,title,15f,Ui.ink,true))
        }
        val statusView=Ui.text(this,"",12f,Ui.muted).apply{tag="host_progress_stage_${key}_status"}
        left.addView(statusView,LinearLayout.LayoutParams(-2,-2).apply{marginStart=d(8)})
        header.addView(left,LinearLayout.LayoutParams(0,-2,1f))
        val summaryView=Ui.text(this,"",13f,Ui.muted).apply{tag="host_progress_stage_${key}_summary"}
        header.addView(summaryView,LinearLayout.LayoutParams(-2,-2))
        rowContainer.addView(header)
        val bar=ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal).apply{
            max=100;progressTintList=ColorStateList.valueOf(Ui.teal);indeterminateTintList=ColorStateList.valueOf(Ui.teal)
            progressBackgroundTintList=ColorStateList.valueOf(Ui.paper);tag="host_progress_stage_${key}_bar"
        }
        rowContainer.addView(bar,LinearLayout.LayoutParams(-1,d(8)).apply{topMargin=d(8)})
        return StageRow(rowContainer,statusView,summaryView,bar)
    }
    override fun onStart() {
        super.onStart();repo.progressListeners.add(listener)
        if(repo.device==null || repo.connectionState!=ConnectionState.CONNECTED)render(HostProgressView(ProgressConnection.NOT_CONNECTED,message="请先连接设备，再查看这台设备的重建进度"))
        else {watching=true;repo.startHostProgress();render(repo.hostProgressView)}
    }
    override fun onStop() {if(watching)repo.stopHostProgress();watching=false;repo.progressListeners.remove(listener);super.onStop()}
    private fun d(value:Int)=Ui.dp(this,value)
    private fun renderStage(row:StageRow,stage:StageProgress,online:Boolean,hasStageBreakdown:Boolean) {
        row.container.alpha=if(stage.status=="not_applicable") 0.45f else 1f
        val tint=if(!online) Ui.muted else when(stage.status) {
            "running" -> Ui.teal
            "completed" -> 0xff1f8a5b.toInt()
            "failed" -> 0xffb84b3b.toInt()
            "stopped" -> 0xffc27d2e.toInt()
            else -> Ui.muted
        }
        row.status.text=stage.statusLabel(online,hasStageBreakdown)
        row.status.setTextColor(tint)
        row.summary.text=stage.summaryText(online)
        val highlight=online && stage.status in setOf("running","completed")
        row.summary.setTextColor(if(highlight) Ui.ink else Ui.muted)
        row.summary.setTypeface(null,if(highlight) Typeface.BOLD else Typeface.NORMAL)
        row.bar.progressTintList=ColorStateList.valueOf(tint)
        row.bar.indeterminateTintList=ColorStateList.valueOf(tint)
        row.bar.isIndeterminate=online && stage.status=="running" && stage.percent==null
        row.bar.progress=if(stage.status in setOf("idle","not_applicable")) 0 else (stage.percent ?: 0)
    }
    private fun render(view:HostProgressView) {
        deviceName.text=repo.device?.name ?: "尚未连接设备"
        val value=view.progress;val online=view.connection==ProgressConnection.ONLINE
        state.text=when(view.connection){ProgressConnection.NOT_CONNECTED->"先连接设备";ProgressConnection.CONNECTING->"正在连接主机";ProgressConnection.DISCONNECTED->"连接已中断";ProgressConnection.UNSUPPORTED->"请更新主机程序";else->value?.title ?: "主机进度暂不可用"}
        state.setTextColor(if(online && value?.state=="failed")0xffb84b3b.toInt() else Ui.ink)
        task.text=if(!online && value!=null)"上次状态：${value.title}" else value?.taskName.orEmpty()
        task.visibility=if(task.text.isEmpty())View.GONE else View.VISIBLE
        val showStages=value?.available==true && value.state!="idle" && (online || view.connection==ProgressConnection.DISCONNECTED)
        stagesContainer.visibility=if(showStages)View.VISIBLE else View.GONE
        if(showStages && value!=null) {
            renderStage(capturingRow,value.capturing,online,value.hasStageBreakdown)
            renderStage(reconstructingRow,value.reconstructing,online,value.hasStageBreakdown)
            renderStage(registeringRow,value.registering,online,value.hasStageBreakdown)
        }
        val active=online && value?.available==true && value.state in listOf("running","stopping")
        elapsed.text=if(value?.available==true && value.state!="idle")"${if(online)"已用时间" else "上次耗时"}  ${duration(value.elapsed)}" else ""
        elapsed.visibility=if(elapsed.text.isEmpty())View.GONE else View.VISIBLE
        detail.text=when {
            !online->view.message
            value?.available!=true->"主机暂未提供最新状态，请保持主机 GUI 和发布服务运行"
            value.detail.isNotBlank()->value.detail
            value.stage=="fusing"->"采集、重建与配准已完成，正在融合点云，请耐心等待"
            value.stage=="cleaning"->"重建已完成，正在自动去背景与转台"
            value.state=="idle"->"等待在主机开始采集或重建"
            active -> if(!value.hasStageBreakdown) {
                "当前主机版本较旧，更新主机后可分别查看采集、重建与配准进度"
            } else {
                val activeText=listOf("采集" to value.capturing,"重建" to value.reconstructing,"配准" to value.registering)
                    .filter{it.second.status=="running"}
                    .joinToString(" · "){(name,stage)->if(stage.current>0)"${name}第 ${stage.current} 组" else "${name}处理中"}
                if(activeText.isNotEmpty()) "正在进行：$activeText" else "正在等待主机完成当前操作"
            }
            else->""
        }
        detail.visibility=if(detail.text.isEmpty())View.GONE else View.VISIBLE
        connection.text=if(online)"实时同步 · 仅查看当前连接设备" else if(value!=null && view.receivedAt>0)"上次更新于 ${((SystemClock.elapsedRealtime()-view.receivedAt)/1000).coerceAtLeast(0)} 秒前" else "仅查看进度，不会控制主机任务"
        action.visibility=if(view.connection in listOf(ProgressConnection.DISCONNECTED,ProgressConnection.NOT_CONNECTED))View.VISIBLE else View.GONE
        action.text=if(view.connection==ProgressConnection.NOT_CONNECTED)"连接设备" else "重新连接"
    }
    private fun duration(seconds:Long):String=if(seconds>=3600)"%02d:%02d:%02d".format(seconds/3600,seconds/60%60,seconds%60) else "%02d:%02d".format(seconds/60,seconds%60)
}
