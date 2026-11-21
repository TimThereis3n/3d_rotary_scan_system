package com.rotaryscan.companion

import org.junit.Assert.*
import org.junit.Test

class HostProgressTest {
    @Test fun titlesReflectSingleParallelAndPostStages() {
        assertEquals("主机空闲", HostProgress(available = true, state = "idle", stage = "idle").title)
        assertEquals("正在采集", HostProgress(
            available = true, state = "running", stage = "capturing",
            capturing = StageProgress("running", 3, 24, 4, 12),
            reconstructing = StageProgress("waiting", 0, 24, 0, 0),
            registering = StageProgress("waiting", 0, 24, 0, 0),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在重建", HostProgress(
            available = true, state = "running", stage = "reconstructing",
            capturing = StageProgress("completed", 24, 24, 24, 100),
            reconstructing = StageProgress("running", 12, 24, 13, 50),
            registering = StageProgress("waiting", 0, 24, 0, 0),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在配准", HostProgress(
            available = true, state = "running", stage = "registering",
            capturing = StageProgress("not_applicable"),
            reconstructing = StageProgress("completed", 24, 24, 24, 100),
            registering = StageProgress("running", 8, 24, 9, 33),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在并行处理", HostProgress(
            available = true, state = "running", stage = "reconstructing",
            capturing = StageProgress("running", 10, 24, 11, 41),
            reconstructing = StageProgress("running", 6, 24, 7, 25),
            registering = StageProgress("waiting", 0, 24, 0, 0),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在并行处理", HostProgress(
            available = true, state = "running", stage = "registering",
            capturing = StageProgress("running", 15, 24, 16, 62),
            reconstructing = StageProgress("running", 11, 24, 12, 45),
            registering = StageProgress("running", 5, 24, 6, 20),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在融合", HostProgress(
            available = true, state = "running", stage = "fusing",
            capturing = StageProgress("completed", 24, 24, 24, 100),
            reconstructing = StageProgress("completed", 24, 24, 24, 100),
            registering = StageProgress("completed", 24, 24, 24, 100),
            hasStageBreakdown = true
        ).title)
        assertEquals("正在清理点云", HostProgress(available = true, state = "running", stage = "cleaning").title)
        assertEquals("正在停止", HostProgress(available = true, state = "stopping", stage = "reconstructing").title)
        assertEquals("任务完成", HostProgress(available = true, state = "completed", stage = "reconstructing").title)
        assertEquals("已停止", HostProgress(available = true, state = "stopped", stage = "reconstructing").title)
        assertEquals("任务失败", HostProgress(available = true, state = "failed", stage = "reconstructing").title)
        assertEquals("主机进度暂不可用", HostProgress(available = false).title)
    }

    @Test fun stageLabelsAndSummariesAcrossOnlineAndOfflineStates() {
        val running = StageProgress("running", 12, 24, 13, 50)
        assertEquals("进行中", running.statusLabel(true))
        assertEquals("12/24 组 · 50%", running.summaryText(true))
        assertEquals("进行中", running.statusLabel(false))
        assertEquals("12/24 组 · 50%", running.summaryText(false))

        val indeterminate = StageProgress("running", 0, 0, 0, null)
        assertEquals("进行中", indeterminate.statusLabel(true))
        assertEquals("处理中", indeterminate.summaryText(true))
        assertEquals("—", indeterminate.summaryText(false))

        val waiting = StageProgress("waiting", 0, 24, 0, 0)
        assertEquals("等待中", waiting.statusLabel(true, hasStageBreakdown = true))
        assertEquals("等待更新主机", waiting.statusLabel(true, hasStageBreakdown = false))
        assertEquals("0/24 组 · 0%", waiting.summaryText(true))

        val notApplicable = StageProgress("not_applicable", 0, 0, 0, null)
        assertEquals("本任务不涉及", notApplicable.statusLabel(true))
        assertEquals("—", notApplicable.summaryText(true))

        assertEquals("已完成", StageProgress("completed", 24, 24, 24, 100).statusLabel(true))
        assertEquals("已停止", StageProgress("stopped", 8, 24, 9, 33).statusLabel(true))
        assertEquals("失败", StageProgress("failed", 5, 24, 6, 20).statusLabel(true))
        assertEquals("空闲", StageProgress("idle").statusLabel(true))
        assertEquals("—", StageProgress("idle").summaryText(true))
    }
}
