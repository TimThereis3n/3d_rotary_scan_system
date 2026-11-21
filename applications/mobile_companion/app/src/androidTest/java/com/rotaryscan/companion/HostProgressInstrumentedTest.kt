package com.rotaryscan.companion

import android.content.Intent
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup
import android.widget.ProgressBar
import android.widget.TextView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import android.util.Base64

@RunWith(AndroidJUnit4::class)
class HostProgressInstrumentedTest {
    private val instrumentation=InstrumentationRegistry.getInstrumentation()
    private val context=instrumentation.targetContext
    private val repo=ModelRepository.get(context)
    private fun views(root:View):List<View> = listOf(root)+(if(root is ViewGroup)(0 until root.childCount).flatMap{views(root.getChildAt(it))}else emptyList())
    private fun field(name:String,value:Any?) { ModelRepository::class.java.getDeclaredField(name).apply{isAccessible=true}.set(repo,value) }
    private fun stageJson(status:String,completed:Int,total:Int,current:Int,percent:Int?):JSONObject=JSONObject()
        .put("status",status).put("completed",completed).put("total",total)
        .put("current",current).put("percent",percent ?: JSONObject.NULL)
    private fun sample(state:String="running",stage:String="reconstructing",percent:Int?=50,
        capturing:JSONObject=stageJson("completed",24,24,24,100),
        reconstructing:JSONObject=stageJson(if(state=="completed")"completed" else if(state=="stopped")"stopped" else if(state=="failed")"failed" else "running",
            if(state=="completed")24 else 12,24,if(state=="completed")24 else 13,if(state=="completed")100 else 50),
        registering:JSONObject=stageJson(if(state=="completed")"completed" else "running",
            if(state=="completed")24 else 3,24,if(state=="completed")24 else 4,if(state=="completed")100 else 12),
        includeStages:Boolean=true
    )=JSONObject()
        .put("version",1).put("device_id","progress-fixture").put("available",true).put("state",state).put("stage",stage)
        .put("task_id","task-1").put("task_name","360° 在线采集与重建").put("completed_groups",12).put("total_groups",24)
        .put("current_group",13).put("progress_percent",percent ?: JSONObject.NULL).put("elapsed_seconds",83).put("detail","").put("warning",false).also {
            if(state=="idle")it.put("completed_groups",0).put("total_groups",0).put("current_group",0).put("task_name","").put("stage","idle").put("elapsed_seconds",0)
            if(state=="completed")it.put("completed_groups",24)
            if(includeStages) {
                val stagesObj=if(state=="idle") JSONObject()
                    .put("capturing",stageJson("idle",0,0,0,null))
                    .put("reconstructing",stageJson("idle",0,0,0,null))
                    .put("registering",stageJson("idle",0,0,0,null))
                else JSONObject().put("capturing",capturing).put("reconstructing",reconstructing).put("registering",registering)
                it.put("stages",stagesObj)
            }
        }
    private fun label(activity:HostProgressActivity,tag:String):String {
        var value="";instrumentation.runOnMainSync{value=(views(activity.window.decorView).first{it.tag==tag} as TextView).text.toString()};return value
    }
    private fun visibility(activity:HostProgressActivity,tag:String):Int {
        var value=View.GONE;instrumentation.runOnMainSync{value=views(activity.window.decorView).first{it.tag==tag}.visibility};return value
    }
    private fun barProgress(activity:HostProgressActivity,tag:String):Int {
        var value=0;instrumentation.runOnMainSync{value=(views(activity.window.decorView).first{it.tag==tag} as ProgressBar).progress};return value
    }
    private fun waitFor(condition:()->Boolean) {
        val end=SystemClock.elapsedRealtime()+15000
        while(!condition() && SystemClock.elapsedRealtime()<end){instrumentation.waitForIdleSync();SystemClock.sleep(80)}
        assertTrue("Progress condition timed out",condition())
    }
    @Test fun parserAndOfflinePresentationStates() {
        val parsed=HostProgress.parse(sample(),"progress-fixture")
        assertTrue(parsed.hasStageBreakdown)
        assertEquals(100,parsed.capturing.percent)
        assertEquals(50,parsed.reconstructing.percent)
        assertEquals(12,parsed.registering.percent)

        val legacy=HostProgress.parse(sample(includeStages=false),"progress-fixture")
        assertFalse(legacy.hasStageBreakdown)
        assertEquals("running",legacy.reconstructing.status)
        assertEquals(50,legacy.reconstructing.percent)
        assertEquals("waiting",legacy.capturing.status)

        val badStagesMissing=sample().apply{getJSONObject("stages").remove("registering")}
        val badStageStatus=sample().apply{getJSONObject("stages").getJSONObject("capturing").put("status","bogus")}
        val badStageDone=sample().apply{getJSONObject("stages").getJSONObject("reconstructing").put("completed",25)}
        val badStageCur=sample().apply{getJSONObject("stages").getJSONObject("registering").put("current",25)}
        val badStagePct=sample().apply{getJSONObject("stages").getJSONObject("registering").put("percent",101)}
        val badStageBool=sample().apply{getJSONObject("stages").getJSONObject("capturing").put("completed",true)}
        for(value in listOf(sample().put("progress_percent",101),sample().put("total_groups",1),sample().put("device_id","wrong"),
            badStagesMissing,badStageStatus,badStageDone,badStageCur,badStagePct,badStageBool)) {
            var rejected=false;try{HostProgress.parse(value,"progress-fixture")}catch(_:Exception){rejected=true};assertTrue(rejected)
        }
        val device=Device("https://127.0.0.1:1","测试 Windows 主机","progress-fixture","1".repeat(64),"x".repeat(43))
        instrumentation.runOnMainSync{repo.stopHostProgress();field("device",device);field("connectionState",ConnectionState.SAVED)}
        val activity=instrumentation.startActivitySync(Intent(context,HostProgressActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as HostProgressActivity
        try {
            assertEquals("先连接设备",label(activity,"host_progress_state"))
            assertEquals(View.GONE,visibility(activity,"host_progress_stages"))
            val folder=File(context.getExternalFilesDir(null),"verification/host-progress").apply{mkdirs()}
            val parallelSample=sample(
                capturing=stageJson("running",14,24,15,58),
                reconstructing=stageJson("running",10,24,11,41),
                registering=stageJson("running",4,24,5,16)
            )
            val offlineRebuildSample=sample(
                capturing=stageJson("not_applicable",0,0,0,null),
                reconstructing=stageJson("running",12,24,13,50),
                registering=stageJson("waiting",0,24,0,0)
            )
            val doneStages=stageJson("completed",24,24,24,100)
            val cases=listOf(
                "parallel" to parallelSample,
                "offline_rebuild" to offlineRebuildSample,
                "legacy" to sample(includeStages=false),
                "fusion" to sample("running","fusing",null,doneStages,doneStages,doneStages),
                "cleanup" to sample("running","cleaning",null,stageJson("not_applicable",0,0,0,null),doneStages,stageJson("not_applicable",0,0,0,null)),
                "stopping" to sample("stopping"),
                "completed" to sample("completed",percent=100),
                "failed" to sample("failed",percent=null),
                "idle" to sample("idle",percent=null)
            )
            for((name,json) in cases) {
                val value=HostProgress.parse(json,"progress-fixture")
                instrumentation.runOnMainSync{field("hostProgressView",HostProgressView(ProgressConnection.ONLINE,value,receivedAt=SystemClock.elapsedRealtime()));repo.progressListeners.forEach{it()}}
                instrumentation.waitForIdleSync();assertEquals(value.title,label(activity,"host_progress_state"))
                if(name=="parallel") {
                    assertEquals("正在并行处理",label(activity,"host_progress_state"))
                    assertEquals(View.VISIBLE,visibility(activity,"host_progress_stages"))
                    assertEquals(58,barProgress(activity,"host_progress_stage_capturing_bar"))
                    assertEquals(41,barProgress(activity,"host_progress_stage_reconstructing_bar"))
                    assertEquals(16,barProgress(activity,"host_progress_stage_registering_bar"))
                } else if(name=="offline_rebuild") {
                    assertEquals("本任务不涉及",label(activity,"host_progress_stage_capturing_status"))
                    assertEquals("—",label(activity,"host_progress_stage_capturing_summary"))
                    assertEquals("等待中",label(activity,"host_progress_stage_registering_status"))
                } else if(name=="legacy") {
                    assertEquals("等待更新主机",label(activity,"host_progress_stage_capturing_status"))
                } else if(name=="idle") {
                    assertEquals(View.GONE,visibility(activity,"host_progress_stages"))
                }
                SystemClock.sleep(300)
                instrumentation.uiAutomation.takeScreenshot().also{bitmap->File(folder,"$name.png").outputStream().use{bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,it)}}
            }
            val last=HostProgress.parse(parallelSample,"progress-fixture")
            instrumentation.runOnMainSync{field("hostProgressView",HostProgressView(ProgressConnection.DISCONNECTED,last,"连接超时",SystemClock.elapsedRealtime()-3000));repo.progressListeners.forEach{it()}}
            assertEquals("连接已中断",label(activity,"host_progress_state"))
            assertEquals(View.VISIBLE,visibility(activity,"host_progress_stages"))
            SystemClock.sleep(300)
            instrumentation.uiAutomation.takeScreenshot().also{bitmap->File(folder,"disconnected.png").outputStream().use{bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,it)}}
            instrumentation.runOnMainSync{repo.stopHostProgress()};assertNull(repo.hostProgressView.progress)
            instrumentation.runOnMainSync{field("device",device.copy(name="测试 Jetson",id="another-device"));field("hostProgressView",HostProgressView(ProgressConnection.NOT_CONNECTED));repo.progressListeners.forEach{it()}}
            assertEquals("先连接设备",label(activity,"host_progress_state"))
            assertEquals(View.GONE,visibility(activity,"host_progress_stages"))
        } finally {instrumentation.runOnMainSync{activity.finish();repo.stopHostProgress();field("device",null);field("connectionState",ConnectionState.NOT_PAIRED)}}
    }
    @Test fun realPinnedTlsProgressAndPollingLifecycle() {
        val encoded=InstrumentationRegistry.getArguments().getString("pairingBase64") ?: return
        val selected=Device.parse(String(Base64.decode(encoded,Base64.NO_WRAP),Charsets.UTF_8))
        val paired=CountDownLatch(1);var error:String?="not completed"
        instrumentation.runOnMainSync{repo.pair(selected){error=it;paired.countDown()}}
        assertTrue(paired.await(15,TimeUnit.SECONDS));assertNull(error)
        waitFor{repo.connectionState==ConnectionState.CONNECTED && repo.connectionStatus.startsWith("已连接 ·")}
        val activity=instrumentation.startActivitySync(Intent(context,HostProgressActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as HostProgressActivity
        try {
            waitFor{repo.hostProgressView.connection==ProgressConnection.ONLINE && repo.hostProgressView.progress?.percent==50}
            assertEquals("正在重建",label(activity,"host_progress_state"))
            assertTrue(label(activity,"host_progress_stage_reconstructing_summary").contains("12/24"))
            val first=repo.hostProgressView.receivedAt;waitFor{repo.hostProgressView.receivedAt>first}
        } finally {instrumentation.runOnMainSync{activity.finish()};instrumentation.waitForIdleSync()}
        waitFor{repo.hostProgressView.progress==null}
    }
}
