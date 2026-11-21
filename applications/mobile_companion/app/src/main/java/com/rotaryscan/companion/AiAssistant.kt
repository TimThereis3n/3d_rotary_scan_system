package com.rotaryscan.companion

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

internal fun jsonObjectToMap(obj: JSONObject): Map<String, Any?> {
    val result = LinkedHashMap<String, Any?>()
    val keys = obj.keys()
    while (keys.hasNext()) {
        val key = keys.next()
        result[key] = convertJsonValue(obj.get(key))
    }
    return result
}

private fun convertJsonValue(value: Any?): Any? = when (value) {
    null, JSONObject.NULL -> null
    is JSONObject -> jsonObjectToMap(value)
    is JSONArray -> (0 until value.length()).map { convertJsonValue(value.get(it)) }
    else -> value
}

private fun reqInt(map: Map<String, Any?>, key: String): Int {
    val v = map[key] as? Number ?: throw IllegalArgumentException("字段 $key 无效")
    return v.toInt()
}

private fun optLong(map: Map<String, Any?>, key: String): Long? = (map[key] as? Number)?.toLong()

private fun optDouble(map: Map<String, Any?>, key: String): Double? {
    val n = map[key] as? Number ?: return null
    val d = n.toDouble()
    return if (d.isFinite()) d else null
}

private fun reqDoubleList3(map: Map<String, Any?>, key: String): List<Double> {
    val raw = map[key] as? List<*> ?: throw IllegalArgumentException("字段 $key 缺失")
    require(raw.size == 3) { "字段 $key 维度无效" }
    return raw.map {
        val d = (it as? Number)?.toDouble() ?: throw IllegalArgumentException("字段 $key 数值无效")
        require(d.isFinite()) { "字段 $key 含非有限数值" }
        d
    }
}

data class AiStatus(
    val available: Boolean,
    val modelName: String = "Qwen3.5-4B (Q4_K_M)",
    val mode: String = "qa_and_inspect",
    val runtimeState: String = "unavailable",
    val blockedReason: String = "",
    val idleUnloadSeconds: Int = 600,
    val activeJobId: String? = null
) {
    fun statusLabel(): String = when (runtimeState) {
        "ready" -> "● 模型已就绪"
        "stopped" -> "○ 待机中 · 提问时自动启动"
        "starting" -> "◌ 正在启动本地模型…"
        "busy" -> "◌ 正在回答上一条问题…"
        "blocked" -> blockedReason.ifBlank { "主机正在扫描或重建，请稍后再试" }
        else -> blockedReason.ifBlank { "当前主机未安装本地 AI 模型" }
    }

    companion object {
        private val validStates = setOf("unavailable", "blocked", "busy", "starting", "ready", "stopped")

        fun parse(value: JSONObject, expectedDeviceId: String = ""): AiStatus =
            parseMap(jsonObjectToMap(value), expectedDeviceId)

        fun parseMap(map: Map<String, Any?>, expectedDeviceId: String = ""): AiStatus {
            require(reqInt(map, "version") == 1) { "AI 服务版本不兼容" }
            if (expectedDeviceId.isNotEmpty() && map.containsKey("device_id")) {
                require(map["device_id"]?.toString() == expectedDeviceId) { "设备编号不匹配" }
            }
            val runtimeState = map["runtime_state"]?.toString().orEmpty()
            require(runtimeState in validStates) { "AI 运行状态无效" }
            val available = (map["available"] as? Boolean) ?: false
            val modelName = map["model_name"]?.toString().orEmpty().ifBlank { "Qwen3.5-4B (Q4_K_M)" }
            val mode = map["mode"]?.toString().orEmpty().ifBlank { "qa_and_inspect" }
            val blockedReason = map["blocked_reason"]?.toString().orEmpty()
            val idleUnloadSeconds = (map["idle_unload_seconds"] as? Number)?.toInt()?.coerceAtLeast(0) ?: 600
            val activeJobId = map["active_job_id"]?.toString()?.takeIf { it.isNotBlank() }
            return AiStatus(available, modelName, mode, runtimeState, blockedReason, idleUnloadSeconds, activeJobId)
        }
    }
}

data class ModelParameters(
    val id: String,
    val name: String,
    val kind: String,
    val resultType: String,
    val vertices: Long,
    val faces: Long,
    val sizeXyzMm: List<Double>,
    val heightAxis: String,
    val heightMm: Double,
    val bboxMinMm: List<Double>,
    val bboxMaxMm: List<Double>,
    val diagonalMm: Double,
    val fileName: String,
    val fileSizeBytes: Long,
    val topologyApplicable: Boolean,
    val closedEdgeTopology: Boolean?,
    val boundaryEdges: Long?,
    val nonmanifoldEdges: Long?,
    val inconsistentWindingEdges: Long?,
    val degenerateFaces: Long?,
    val signedVolumeMm3: Double?,
    val volumeCm3: Double?,
    val selfIntersectionsChecked: Boolean,
    val topologyNote: String
) {
    fun dimensionsText(): String =
        (0..2).joinToString(" × ") { String.format(Locale.US, "%.2f", sizeXyzMm[it]) } + " mm"

    fun kindLabel(): String = if (kind == "mesh") "三角网格" else "点云"

    fun topologySummary(): String = when {
        !topologyApplicable -> topologyNote.ifBlank { "点云模型（无三角面）" }
        closedEdgeTopology == true -> {
            val vol = volumeCm3?.let { String.format(Locale.US, " · 体积约 %.2f cm³", it) } ?: ""
            "已封闭$vol"
        }
        closedEdgeTopology == false ->
            "未封闭（边界边 ${boundaryEdges ?: 0} · 非流形 ${nonmanifoldEdges ?: 0} · 绕序异常 ${inconsistentWindingEdges ?: 0}）"
        else -> topologyNote.ifBlank { "未计算边拓扑" }
    }

    companion object {
        fun parse(value: JSONObject): ModelParameters = parseMap(jsonObjectToMap(value))

        fun parseMap(map: Map<String, Any?>): ModelParameters {
            val id = map["id"]?.toString().orEmpty()
            require(id.matches(Regex("[a-f0-9]{24}"))) { "模型参数编号无效" }
            val name = map["name"]?.toString().orEmpty()
            val kind = map["kind"]?.toString().orEmpty()
            require(kind in setOf("point_cloud", "mesh")) { "模型类型无效" }
            val resultType = map["result_type"]?.toString().orEmpty().ifBlank { "other" }
            val vertices = optLong(map, "vertices") ?: 0L
            val faces = optLong(map, "faces") ?: 0L
            val sizeXyz = reqDoubleList3(map, "size_xyz_mm")
            val heightAxis = map["height_axis"]?.toString().orEmpty().ifBlank { "y" }
            val heightMm = optDouble(map, "height_mm") ?: sizeXyz[1]
            val bboxMin = reqDoubleList3(map, "bbox_min_mm")
            val bboxMax = reqDoubleList3(map, "bbox_max_mm")
            val diagonalMm = optDouble(map, "diagonal_mm") ?: 0.0
            val fileName = map["file_name"]?.toString().orEmpty()
            val fileSizeBytes = optLong(map, "file_size_bytes") ?: 0L
            val topologyApplicable = (map["topology_applicable"] as? Boolean) ?: false
            val closedEdgeTopology = map["closed_edge_topology"] as? Boolean
            val boundaryEdges = optLong(map, "boundary_edges")
            val nonmanifoldEdges = optLong(map, "nonmanifold_edges")
            val inconsistentWindingEdges = optLong(map, "inconsistent_winding_edges")
            val degenerateFaces = optLong(map, "degenerate_faces")
            val signedVolumeMm3 = optDouble(map, "signed_volume_mm3")
            val volumeCm3 = optDouble(map, "volume_cm3")
            val selfIntersectionsChecked = (map["self_intersections_checked"] as? Boolean) ?: false
            val topologyNote = map["topology_note"]?.toString().orEmpty()
            return ModelParameters(
                id, name, kind, resultType, vertices, faces, sizeXyz, heightAxis, heightMm,
                bboxMin, bboxMax, diagonalMm, fileName, fileSizeBytes, topologyApplicable,
                closedEdgeTopology, boundaryEdges, nonmanifoldEdges, inconsistentWindingEdges,
                degenerateFaces, signedVolumeMm3, volumeCm3, selfIntersectionsChecked, topologyNote
            )
        }
    }
}

data class AiJob(
    val jobId: String,
    val status: String,
    val stage: String,
    val stageLabel: String,
    val elapsedSeconds: Double,
    val answer: String,
    val error: String,
    val toolsUsed: List<String>,
    val parameters: ModelParameters?,
    val generationTps: Double?
) {
    companion object {
        private val validStatuses = setOf("running", "completed", "failed")

        fun parse(value: JSONObject, expectedDeviceId: String = ""): AiJob =
            parseMap(jsonObjectToMap(value), expectedDeviceId)

        fun parseMap(map: Map<String, Any?>, expectedDeviceId: String = ""): AiJob {
            require(reqInt(map, "version") == 1) { "AI 任务数据版本不兼容" }
            if (expectedDeviceId.isNotEmpty() && map.containsKey("device_id")) {
                require(map["device_id"]?.toString() == expectedDeviceId) { "设备身份不匹配" }
            }
            val jobId = map["job_id"]?.toString().orEmpty()
            require(jobId.matches(Regex("[a-f0-9]{24}"))) { "AI 任务编号无效" }
            val status = map["status"]?.toString().orEmpty()
            require(status in validStatuses) { "AI 任务状态无效" }
            val stage = map["stage"]?.toString().orEmpty()
            val stageLabel = map["stage_label"]?.toString().orEmpty()
            val elapsed = optDouble(map, "elapsed_seconds") ?: 0.0
            val answer = map["answer"]?.toString().orEmpty()
            val error = map["error"]?.toString().orEmpty()
            val toolsUsed = (map["tools_used"] as? List<*>)?.mapNotNull { it?.toString()?.takeIf(String::isNotBlank) } ?: emptyList()
            @Suppress("UNCHECKED_CAST")
            val rawParams = map["parameters"] as? Map<String, Any?>
            val parameters = rawParams?.let { ModelParameters.parseMap(it) }
            @Suppress("UNCHECKED_CAST")
            val rawTimings = map["timings"] as? Map<String, Any?>
            val genTps = rawTimings?.let { optDouble(it, "generation_tps") }
            return AiJob(jobId, status, stage, stageLabel, elapsed, answer, error, toolsUsed, parameters, genTps)
        }
    }
}

data class AiChatMessage(
    val role: String,
    val text: String,
    val parameters: ModelParameters? = null,
    val meta: String = "",
    val isError: Boolean = false
) {
    companion object {
        fun buildHistoryEntries(messages: List<AiChatMessage>, maxTurns: Int = 6): List<Pair<String, String>> {
            if (maxTurns <= 0) return emptyList()
            return messages.asSequence()
                .filter { !it.isError && it.role in setOf("user", "assistant") }
                .map { it.role to it.text.trim() }
                .filter { it.second.isNotEmpty() }
                .map { it.first to it.second.take(800) }
                .toList()
                .takeLast(maxTurns)
        }

        fun buildHistoryPayload(messages: List<AiChatMessage>, maxTurns: Int = 6): JSONArray =
            JSONArray().apply {
                buildHistoryEntries(messages, maxTurns).forEach { (role, content) ->
                    put(JSONObject().put("role", role).put("content", content))
                }
            }
    }
}
