package com.rotaryscan.companion

import org.junit.Assert.*
import org.junit.Test

class AiAssistantTest {
    private val sampleId = "a1b2c3d4e5f60123456789ab"
    private val sampleJobId = "ffeeddccbbaa998877665544"

    private fun baseParamsMap(kind: String = "mesh"): MutableMap<String, Any?> = linkedMapOf(
        "id" to sampleId,
        "revision" to "0".repeat(64),
        "name" to "大卫网格",
        "kind" to kind,
        "result_type" to if (kind == "mesh") "mesh" else "merged",
        "vertices" to 105089,
        "faces" to if (kind == "mesh") 210170 else 0,
        "size_xyz_mm" to listOf(54.44, 89.42, 54.24),
        "height_axis" to "y",
        "height_mm" to 89.42,
        "bbox_min_mm" to listOf(-35.53, -50.36, 359.64),
        "bbox_max_mm" to listOf(18.91, 39.06, 413.89),
        "diagonal_mm" to 117.91,
        "file_name" to if (kind == "mesh") "original.stl" else "original.ply",
        "file_size_bytes" to 10508584L,
        "self_intersections_checked" to false
    )

    @Test fun statusParsesStatesAndRejectsMismatchedDeviceOrVersion() {
        val ready = AiStatus.parseMap(
            mapOf(
                "version" to 1,
                "device_id" to "dev-1",
                "available" to true,
                "model_name" to "Qwen3.5-4B (Q4_K_M)",
                "mode" to "qa_and_inspect",
                "runtime_state" to "ready",
                "blocked_reason" to "",
                "idle_unload_seconds" to 600,
                "active_job_id" to null
            ),
            expectedDeviceId = "dev-1"
        )
        assertTrue(ready.available)
        assertEquals("ready", ready.runtimeState)
        assertTrue(ready.statusLabel().contains("模型已就绪"))

        val stopped = AiStatus.parseMap(
            mapOf("version" to 1, "available" to true, "runtime_state" to "stopped")
        )
        assertTrue(stopped.statusLabel().contains("提问时自动启动"))

        val blocked = AiStatus.parseMap(
            mapOf(
                "version" to 1,
                "available" to false,
                "runtime_state" to "blocked",
                "blocked_reason" to "主机正在执行扫描或重建任务"
            )
        )
        assertFalse(blocked.available)
        assertEquals("主机正在执行扫描或重建任务", blocked.statusLabel())

        assertThrows(IllegalArgumentException::class.java) {
            AiStatus.parseMap(
                mapOf("version" to 1, "device_id" to "other", "available" to true, "runtime_state" to "ready"),
                expectedDeviceId = "dev-1"
            )
        }
        assertThrows(IllegalArgumentException::class.java) {
            AiStatus.parseMap(mapOf("version" to 1, "available" to true, "runtime_state" to "corrupt"))
        }
    }

    @Test fun modelParametersParsesClosedOpenAndPointCloud() {
        val closedMap = baseParamsMap("mesh").apply {
            put("topology_applicable", true)
            put("closed_edge_topology", true)
            put("boundary_edges", 0)
            put("nonmanifold_edges", 0)
            put("inconsistent_winding_edges", 0)
            put("degenerate_faces", 0)
            put("signed_volume_mm3", 106628.3)
            put("volume_cm3", 106.63)
            put("topology_note", "边拓扑检查不含自交检测")
        }
        val closed = ModelParameters.parseMap(closedMap)
        assertEquals("54.44 × 89.42 × 54.24 mm", closed.dimensionsText())
        assertEquals("三角网格", closed.kindLabel())
        assertTrue(closed.topologySummary().contains("已封闭"))
        assertTrue(closed.topologySummary().contains("106.63 cm³"))
        assertFalse(closed.selfIntersectionsChecked)

        val openMap = baseParamsMap("mesh").apply {
            put("topology_applicable", true)
            put("closed_edge_topology", false)
            put("boundary_edges", 12)
            put("nonmanifold_edges", 1)
            put("inconsistent_winding_edges", 2)
            put("degenerate_faces", 3)
        }
        val open = ModelParameters.parseMap(openMap)
        assertTrue(open.topologySummary().contains("未封闭"))
        assertTrue(open.topologySummary().contains("边界边 12"))

        val cloudMap = baseParamsMap("point_cloud").apply {
            put("topology_applicable", false)
            put("closed_edge_topology", null)
            put("topology_note", "当前模型是点云，不含三角面与边拓扑")
        }
        val cloud = ModelParameters.parseMap(cloudMap)
        assertEquals("点云", cloud.kindLabel())
        assertFalse(cloud.topologyApplicable)
        assertNull(cloud.closedEdgeTopology)
        assertTrue(cloud.topologySummary().contains("点云"))
    }

    @Test fun jobParsesNestedParametersAndTimings() {
        val jobMap = mapOf(
            "version" to 1,
            "device_id" to "dev-1",
            "job_id" to sampleJobId,
            "status" to "completed",
            "stage" to "completed",
            "stage_label" to "回答完成",
            "elapsed_seconds" to 6.4,
            "answer" to "模型高度为 89.42 mm。",
            "error" to "",
            "tools_used" to listOf("get_model_parameters"),
            "parameters" to baseParamsMap("mesh").apply {
                put("topology_applicable", true)
                put("closed_edge_topology", true)
            },
            "timings" to mapOf("elapsed_seconds" to 6.4, "generation_tps" to 6.23)
        )
        val job = AiJob.parseMap(jobMap, expectedDeviceId = "dev-1")
        assertEquals("completed", job.status)
        assertEquals(listOf("get_model_parameters"), job.toolsUsed)
        assertNotNull(job.parameters)
        assertEquals(89.42, job.parameters!!.heightMm, 1e-6)
        assertEquals(6.23, job.generationTps!!, 1e-6)
    }

    @Test fun historyFiltersErrorsUnknownRolesAndCapsTurnsAndLength() {
        val longText = "x".repeat(950)
        val msgs = listOf(
            AiChatMessage("system", "should be ignored"),
            AiChatMessage("user", "  第一问  "),
            AiChatMessage("assistant", "错误答复", isError = true),
            AiChatMessage("user", "   "),
            AiChatMessage("assistant", "一答"),
            AiChatMessage("user", "二问"),
            AiChatMessage("assistant", "二答"),
            AiChatMessage("user", "三问"),
            AiChatMessage("assistant", "三答"),
            AiChatMessage("user", longText),
            AiChatMessage("assistant", "四答")
        )
        val entries = AiChatMessage.buildHistoryEntries(msgs, maxTurns = 6)
        assertEquals(6, entries.size)
        assertEquals("二问", entries[0].second)
        assertEquals("user", entries[4].first)
        assertEquals(800, entries[4].second.length)
        assertEquals("四答", entries[5].second)
    }
}
