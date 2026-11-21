package com.rotaryscan.companion

import org.json.JSONObject

data class StageProgress(
    val status:String="idle",
    val completed:Int=0,
    val total:Int=0,
    val current:Int=0,
    val percent:Int?=null
) {
    fun statusLabel(online:Boolean,hasStageBreakdown:Boolean=true):String=when {
        !hasStageBreakdown && status=="waiting" -> "等待更新主机"
        status=="running" -> if(online) "进行中" else "进行中"
        status=="completed" -> "已完成"
        status=="waiting" -> "等待中"
        status=="stopped" -> "已停止"
        status=="failed" -> "失败"
        status=="not_applicable" -> "本任务不涉及"
        else -> "空闲"
    }
    fun summaryText(online:Boolean):String=when {
        status in setOf("idle","not_applicable") -> "—"
        total>0 && percent!=null -> "$completed/$total 组 · $percent%"
        online && status=="running" && percent==null -> "处理中"
        else -> "—"
    }
}

data class HostProgress(val available:Boolean,val state:String="unavailable",val stage:String="idle",
    val taskId:String="",val taskName:String="",val completed:Int=0,val total:Int=0,val current:Int=0,
    val percent:Int?=null,val elapsed:Long=0,val detail:String="",val warning:Boolean=false,val reason:String="",
    val capturing:StageProgress=StageProgress(),val reconstructing:StageProgress=StageProgress(),
    val registering:StageProgress=StageProgress(),val hasStageBreakdown:Boolean=false) {
    val title:String get()=when(state) {
        "idle"->"主机空闲";"stopping"->"正在停止";"completed"->"任务完成";"stopped"->"已停止";"failed"->"任务失败"
        "running"->when {
            stage=="fusing" -> "正在融合"
            stage=="cleaning" -> "正在清理点云"
            listOf(capturing,reconstructing,registering).count{it.status=="running"}>=2 -> "正在并行处理"
            stage=="capturing" -> "正在采集"
            stage=="registering" -> "正在配准"
            else -> "正在重建"
        }
        else->"主机进度暂不可用"
    }
    companion object {
        private val validStageStatuses=setOf("idle","waiting","running","completed","stopped","failed","not_applicable")
        private fun numberIn(obj:JSONObject,key:String,limit:Long):Long {
            val raw=obj.get(key);require(raw is Number){"主机进度数值无效"}
            val result=raw.toLong();require(raw.toDouble().isFinite() && raw.toDouble()==result.toDouble() && result in 0..limit){"主机进度数值无效"};return result
        }
        private fun parseStage(obj:JSONObject):StageProgress {
            val status=obj.getString("status")
            require(status in validStageStatuses){"主机分阶段状态无效"}
            val total=numberIn(obj,"total",1_000_000).toInt()
            val completed=numberIn(obj,"completed",total.toLong()).toInt()
            val current=numberIn(obj,"current",total.toLong()).toInt()
            val percent=if(obj.isNull("percent"))null else numberIn(obj,"percent",100).toInt()
            return StageProgress(status,completed,total,current,percent)
        }
        fun parse(value:JSONObject,deviceId:String):HostProgress {
            require(value.getInt("version")==1 && value.getString("device_id")==deviceId) {"主机身份或进度版本不匹配"}
            if(!value.getBoolean("available"))return HostProgress(false,reason=value.optString("reason").take(32))
            val state=value.getString("state");val stage=value.getString("stage")
            require(state in setOf("idle","running","stopping","completed","stopped","failed") && stage in setOf("idle","capturing","reconstructing","registering","fusing","cleaning")) {"主机任务状态无效"}
            fun text(key:String,limit:Int):String=value.getString(key).also {require(it.length<=limit){"主机进度文本过长"}}
            val total=numberIn(value,"total_groups",1_000_000).toInt();val completed=numberIn(value,"completed_groups",total.toLong()).toInt();val current=numberIn(value,"current_group",total.toLong()).toInt()
            val percent=if(value.isNull("progress_percent"))null else numberIn(value,"progress_percent",100).toInt()
            val hasBreakdown=value.has("stages") && !value.isNull("stages")
            val (cap,rec,reg)=if(hasBreakdown) {
                val stagesObj=value.getJSONObject("stages")
                Triple(parseStage(stagesObj.getJSONObject("capturing")),
                    parseStage(stagesObj.getJSONObject("reconstructing")),
                    parseStage(stagesObj.getJSONObject("registering")))
            } else {
                val mappedState=if(state=="stopping")"running" else state
                fun fallback(key:String):StageProgress=when {
                    state=="idle" -> StageProgress("idle")
                    stage==key -> StageProgress(mappedState,completed,total,current,percent)
                    else -> StageProgress("waiting")
                }
                Triple(fallback("capturing"),fallback("reconstructing"),fallback("registering"))
            }
            return HostProgress(true,state,stage,text("task_id",64),text("task_name",96),completed,total,current,percent,
                numberIn(value,"elapsed_seconds",31_536_000),text("detail",240),value.getBoolean("warning"),"",cap,rec,reg,hasBreakdown)
        }
    }
}

enum class ProgressConnection { CONNECTING,ONLINE,DISCONNECTED,UNSUPPORTED,NOT_CONNECTED }
data class HostProgressView(val connection:ProgressConnection=ProgressConnection.CONNECTING,
    val progress:HostProgress?=null,val message:String="正在读取主机进度…",val receivedAt:Long=0)
