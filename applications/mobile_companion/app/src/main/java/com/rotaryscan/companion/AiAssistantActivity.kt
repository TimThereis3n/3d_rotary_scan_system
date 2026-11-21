package com.rotaryscan.companion

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.WindowInsets
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import java.util.Locale

class AiAssistantActivity : Activity() {
    private lateinit var repo: ModelRepository
    private lateinit var subtitleView: TextView
    private lateinit var unloadLink: TextView
    private lateinit var statusText: TextView
    private lateinit var statusActionLink: TextView
    private lateinit var boundModelText: TextView
    private lateinit var quickParamsBtn: TextView
    private lateinit var quickChipsRow: LinearLayout
    private lateinit var chatScroll: ScrollView
    private lateinit var chatContainer: LinearLayout
    private lateinit var inputEdit: EditText
    private lateinit var sendBtn: TextView

    private val messages = mutableListOf<AiChatMessage>()
    private var aiStatus: AiStatus? = null
    private var statusMessage: String = "正在检查主机 AI 状态…"
    private var boundModelId: String? = null
    private var boundModelName: String? = null
    private var activeJob: AiJob? = null
    private var busyRequest: Boolean = false
    private var pollInFlight: Boolean = false
    private var isStarted: Boolean = false
    private var destroyed: Boolean = false

    private val handler = Handler(Looper.getMainLooper())
    private val pollRunnable = object : Runnable {
        override fun run() {
            val current = activeJob
            if (!isStarted || destroyed || current == null || current.status != "running") return
            if (!pollInFlight) {
                pollInFlight = true
                repo.pollAiJob(current.jobId) { updated, error ->
                    pollInFlight = false
                    if (destroyed) return@pollAiJob
                    if (activeJob?.jobId != current.jobId) return@pollAiJob
                    if (error != null) {
                        activeJob = null
                        messages.add(AiChatMessage("assistant", error, isError = true))
                        renderAll()
                        refreshAiStatus()
                        return@pollAiJob
                    }
                    if (updated != null) {
                        if (updated.status == "running") {
                            activeJob = updated
                            renderChat()
                            if (isStarted) handler.postDelayed(this, 1000L)
                        } else {
                            activeJob = null
                            if (updated.status == "completed") {
                                val metaParts = mutableListOf<String>()
                                metaParts.add(String.format(Locale.US, "耗时 %.1fs", updated.elapsedSeconds))
                                updated.generationTps?.let { metaParts.add(String.format(Locale.US, "%.1f tok/s", it)) }
                                if (updated.toolsUsed.isNotEmpty()) {
                                    metaParts.add("工具：" + updated.toolsUsed.joinToString(", "))
                                }
                                messages.add(
                                    AiChatMessage(
                                        role = "assistant",
                                        text = updated.answer,
                                        parameters = updated.parameters,
                                        meta = metaParts.joinToString(" · ")
                                    )
                                )
                            } else {
                                messages.add(
                                    AiChatMessage(
                                        role = "assistant",
                                        text = updated.error.ifBlank { "AI 处理失败，请重试" },
                                        parameters = updated.parameters,
                                        isError = true
                                    )
                                )
                            }
                            renderAll()
                            refreshAiStatus()
                        }
                    }
                }
            } else if (isStarted) {
                handler.postDelayed(this, 1000L)
            }
        }
    }

    private val repoListener: () -> Unit = {
        if (!destroyed && !isFinishing) {
            if (boundModelId != null && boundModelName.isNullOrBlank()) {
                val matched = repo.remote.firstOrNull { it.optString("id") == boundModelId }
                if (matched != null) boundModelName = matched.optString("name")
            }
            renderControls()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        repo = ModelRepository.get(this)

        boundModelId = savedInstanceState?.getString("bound_model_id")
            ?: intent.getStringExtra("model_id")?.takeIf { it.matches(Regex("[a-f0-9]{24}")) }
        boundModelName = savedInstanceState?.getString("bound_model_name")
            ?: intent.getStringExtra("model_name")?.takeIf { it.isNotBlank() }

        val outer = Ui.column(this).apply { setBackgroundColor(Ui.paper) }

        val header = Ui.row(this).apply {
            setBackgroundColor(Color.WHITE)
            setPadding(d(14), d(10), d(16), d(10))
        }
        header.addView(Ui.link(this, "‹ 返回") { finish() }.apply { tag = "ai_back" })
        val titleCol = Ui.column(this).apply { setPadding(d(6), 0, d(6), 0) }
        titleCol.addView(Ui.text(this, "AI 助手", 19f, Ui.ink, true))
        subtitleView = Ui.text(this, "Qwen3.5-4B", 11f, Ui.muted)
        titleCol.addView(subtitleView)
        header.addView(titleCol, LinearLayout.LayoutParams(0, -2, 1f))
        unloadLink = Ui.link(this, "卸载模型") { confirmUnload() }.apply {
            tag = "ai_unload"
            visibility = View.GONE
        }
        header.addView(unloadLink)
        outer.addView(header)

        val statusBar = Ui.row(this).apply {
            background = Ui.background(Color.WHITE, d(12))
            setPadding(d(14), d(10), d(14), d(10))
        }
        statusText = Ui.text(this, statusMessage, 12f, Ui.muted).apply { tag = "ai_status_text" }
        statusBar.addView(statusText, LinearLayout.LayoutParams(0, -2, 1f))
        statusActionLink = Ui.link(this, "刷新") {
            if (repo.device == null) {
                startActivity(Intent(this@AiAssistantActivity, MainActivity::class.java).putExtra("open_connection", true))
                finish()
            } else {
                refreshAiStatus()
            }
        }.apply {
            setPadding(d(8), d(4), d(4), d(4))
        }
        statusBar.addView(statusActionLink)
        outer.addView(statusBar, LinearLayout.LayoutParams(-1, -2).apply {
            topMargin = d(10); marginStart = d(14); marginEnd = d(14)
        })

        val modelBar = Ui.column(this).apply {
            background = Ui.background(Color.WHITE, d(12))
            setPadding(d(14), d(10), d(14), d(10))
        }
        val modelTop = Ui.row(this)
        boundModelText = Ui.text(this, "", 13f, Ui.ink, true).apply { tag = "ai_bound_model" }
        modelTop.addView(boundModelText, LinearLayout.LayoutParams(0, -2, 1f))
        modelTop.addView(Ui.button(this, "切换模型", false) { chooseBoundModel() }.apply {
            tag = "ai_switch_model"
            setPadding(d(12), d(8), d(12), d(8))
            textSize = 12f
        })
        quickParamsBtn = Ui.button(this, "快速查参数", false) { fetchQuickParams() }.apply {
            tag = "ai_quick_params"
            setPadding(d(12), d(8), d(12), d(8))
            textSize = 12f
        }
        modelTop.addView(quickParamsBtn, LinearLayout.LayoutParams(-2, -2).apply { marginStart = d(8) })
        modelBar.addView(modelTop)

        quickChipsRow = Ui.row(this).apply { setPadding(0, d(8), 0, 0) }
        val chipsScroll = HorizontalScrollView(this).apply {
            isHorizontalScrollBarEnabled = false
            addView(quickChipsRow)
        }
        modelBar.addView(chipsScroll)
        outer.addView(modelBar, LinearLayout.LayoutParams(-1, -2).apply {
            topMargin = d(8); marginStart = d(14); marginEnd = d(14)
        })

        chatScroll = ScrollView(this).apply {
            isFillViewport = true
            clipToPadding = false
        }
        chatContainer = Ui.column(this).apply { setPadding(d(14), d(10), d(14), d(14)) }
        chatScroll.addView(chatContainer)
        outer.addView(chatScroll, LinearLayout.LayoutParams(-1, 0, 1f))

        val inputBar = Ui.row(this).apply {
            setBackgroundColor(Color.WHITE)
            setPadding(d(12), d(10), d(12), d(10))
        }
        inputEdit = EditText(this).apply {
            hint = "输入问题，或询问模型参数…"
            textSize = 14f
            setTextColor(Ui.ink)
            setHintTextColor(Ui.muted)
            background = Ui.background(Ui.paper, d(12))
            setPadding(d(12), d(10), d(12), d(10))
            minLines = 1
            maxLines = 4
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE
            tag = "ai_input"
        }
        inputBar.addView(inputEdit, LinearLayout.LayoutParams(0, -2, 1f))
        sendBtn = Ui.button(this, "发送", true) {
            val text = inputEdit.text.toString().trim()
            if (text.isNotEmpty()) {
                inputEdit.setText("")
                sendPrompt(text)
            }
        }.apply {
            tag = "ai_send"
            setPadding(d(16), d(11), d(16), d(11))
        }
        inputBar.addView(sendBtn, LinearLayout.LayoutParams(-2, -2).apply { marginStart = d(8) })
        outer.addView(inputBar)

        setContentView(outer)
        applySystemAndImeInsets(outer)
        renderAll()
    }

    private fun applySystemAndImeInsets(root: View) {
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility =
            View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR or View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR
        root.setOnApplyWindowInsetsListener { view, insets ->
            if (Build.VERSION.SDK_INT >= 30) {
                val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.ime())
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            } else {
                @Suppress("DEPRECATION")
                view.setPadding(
                    insets.systemWindowInsetLeft,
                    insets.systemWindowInsetTop,
                    insets.systemWindowInsetRight,
                    insets.systemWindowInsetBottom
                )
            }
            insets
        }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        outState.putString("bound_model_id", boundModelId)
        outState.putString("bound_model_name", boundModelName)
        super.onSaveInstanceState(outState)
    }

    override fun onStart() {
        super.onStart()
        isStarted = true
        repo.listeners.add(repoListener)
        if (repo.device != null && repo.remote.isEmpty() && repo.connectionState != ConnectionState.CONNECTING) {
            repo.refresh()
        }
        refreshAiStatus()
        if (activeJob?.status == "running") {
            handler.removeCallbacks(pollRunnable)
            handler.postDelayed(pollRunnable, 300L)
        }
    }

    override fun onStop() {
        isStarted = false
        handler.removeCallbacks(pollRunnable)
        repo.listeners.remove(repoListener)
        super.onStop()
    }

    override fun onDestroy() {
        destroyed = true
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
    }

    private fun d(value: Int) = Ui.dp(this, value)

    private fun refreshAiStatus() {
        val device = repo.device
        if (device == null) {
            aiStatus = null
            statusMessage = "请先连接 Jetson 工作站后使用本地 AI 助手"
            renderControls()
            return
        }
        repo.fetchAiStatus { status, error ->
            if (destroyed) return@fetchAiStatus
            if (status != null) {
                aiStatus = status
                statusMessage = status.statusLabel()
            } else {
                aiStatus = null
                statusMessage = error ?: "暂时无法获取主机 AI 状态"
            }
            renderControls()
        }
    }

    private fun chooseBoundModel() {
        val remoteModels = repo.remote
        val labels = mutableListOf("不绑定模型（通用问答）")
        val ids = mutableListOf<String?>(null)
        val names = mutableListOf<String?>(null)
        remoteModels.forEach { item ->
            val id = item.optString("id")
            if (id.matches(Regex("[a-f0-9]{24}"))) {
                val name = item.optString("name", "未命名模型")
                val kind = if (item.optString("kind") == "mesh") "网格" else "点云"
                labels.add("$name（$kind）")
                ids.add(id)
                names.add(name)
            }
        }
        if (remoteModels.isEmpty() && repo.device != null) {
            repo.refresh()
        }
        AlertDialog.Builder(this)
            .setTitle(if (remoteModels.isEmpty()) "选择模型（正在刷新列表）" else "选择要提问的已发布模型")
            .setItems(labels.toTypedArray()) { _, which ->
                boundModelId = ids[which]
                boundModelName = names[which]
                renderControls()
            }
            .setNegativeButton("取消", null)
            .show()
    }

    private fun fetchQuickParams() {
        val id = boundModelId ?: return
        if (busyRequest || activeJob != null) return
        if (repo.device == null) {
            toast("请先连接设备")
            return
        }
        busyRequest = true
        messages.add(AiChatMessage("user", "查看当前模型参数"))
        renderAll()
        repo.fetchModelParameters(id) { params, error ->
            if (destroyed) return@fetchModelParameters
            busyRequest = false
            if (params != null) {
                val summary = "${params.name}（${params.kindLabel()}）参数如下："
                messages.add(AiChatMessage("assistant", summary, parameters = params))
            } else {
                messages.add(AiChatMessage("assistant", error ?: "读取模型参数失败", isError = true))
            }
            renderAll()
        }
    }

    private fun sendPrompt(prompt: String) {
        if (repo.device == null) {
            toast("请先连接 Jetson")
            return
        }
        if (busyRequest || activeJob != null) {
            toast("上一条问题仍在处理中，请稍候")
            return
        }
        val historyPayload = AiChatMessage.buildHistoryPayload(messages)
        messages.add(AiChatMessage("user", prompt))
        busyRequest = true
        renderAll()
        repo.submitAiJob(prompt, boundModelId, historyPayload) { job, error ->
            if (destroyed) return@submitAiJob
            busyRequest = false
            if (job != null) {
                activeJob = job
                renderAll()
                if (isStarted) {
                    handler.removeCallbacks(pollRunnable)
                    handler.postDelayed(pollRunnable, 600L)
                }
            } else {
                messages.add(AiChatMessage("assistant", error ?: "发送问题失败，请重试", isError = true))
                renderAll()
                refreshAiStatus()
            }
        }
    }

    private fun confirmUnload() {
        if (busyRequest || activeJob != null) return
        AlertDialog.Builder(this)
            .setTitle("卸载本地模型？")
            .setMessage("释放 Jetson 上 Qwen3.5-4B 占用的内存。下次提问时会自动按需重新唤醒。")
            .setNegativeButton("取消", null)
            .setPositiveButton("释放内存") { _, _ ->
                busyRequest = true
                renderControls()
                repo.unloadAiModel { msg, err ->
                    if (destroyed) return@unloadAiModel
                    busyRequest = false
                    toast(msg ?: err ?: "操作完成")
                    refreshAiStatus()
                }
            }
            .show()
    }

    private fun renderAll() {
        renderControls()
        renderChat()
    }

    private fun renderControls() {
        val device = repo.device
        subtitleView.text = if (device != null) {
            "Qwen3.5-4B · ${device.name}"
        } else {
            "Qwen3.5-4B"
        }

        val currentStatus = aiStatus
        statusText.text = statusMessage
        statusText.setTextColor(
            when {
                device == null -> Ui.muted
                currentStatus?.runtimeState == "ready" -> Ui.teal
                currentStatus?.runtimeState in setOf("blocked", "unavailable") -> 0xffb84b3b.toInt()
                else -> Ui.muted
            }
        )
        statusActionLink.text = if (device == null) "去连接" else "刷新状态"
        unloadLink.visibility = if (currentStatus?.runtimeState == "ready" && activeJob == null && !busyRequest) {
            View.VISIBLE
        } else {
            View.GONE
        }

        val hasBound = !boundModelId.isNullOrBlank()
        boundModelText.text = if (hasBound) {
            "当前模型：${boundModelName ?: boundModelId}"
        } else {
            "当前模型：未绑定（可随时切换）"
        }
        val isBusy = busyRequest || activeJob != null
        val canUseHost = device != null && !isBusy
        quickParamsBtn.isEnabled = canUseHost && hasBound
        quickParamsBtn.alpha = if (quickParamsBtn.isEnabled) 1f else 0.45f

        val canAskAi = canUseHost && (currentStatus == null || currentStatus.available)
        sendBtn.isEnabled = canAskAi
        sendBtn.alpha = if (canAskAi) 1f else 0.45f

        quickChipsRow.removeAllViews()
        val chips = if (hasBound) {
            listOf("查尺寸与高度", "检查网格拓扑", "打印前注意什么", "已发布哪些模型", "主机现在状态")
        } else {
            listOf("已发布哪些模型", "主机现在状态", "点云和网格有什么区别")
        }
        chips.forEachIndexed { idx, label ->
            val chip = Ui.button(this, label, false) { sendPrompt(label) }.apply {
                textSize = 12f
                setPadding(d(12), d(7), d(12), d(7))
                isEnabled = canAskAi
                alpha = if (canAskAi) 1f else 0.45f
            }
            quickChipsRow.addView(chip, LinearLayout.LayoutParams(-2, -2).apply {
                if (idx > 0) marginStart = d(8)
            })
        }
    }

    private fun renderChat() {
        chatContainer.removeAllViews()
        if (messages.isEmpty() && activeJob == null) {
            val welcome = Ui.column(this).apply {
                background = Ui.background(Color.WHITE, d(16))
                setPadding(d(18), d(16), d(18), d(16))
            }
            welcome.addView(Ui.text(this, "AI 模型助手", 16f, Ui.ink, true))
            welcome.addView(
                Ui.text(
                    this,
                    "可询问已发布模型的 XYZ 尺寸、高度、点数/面数、网格封闭性或主机状态。\n首次提问将自动启动 Jetson 本地模型（约 3–5 秒）。",
                    13f,
                    Ui.muted
                ),
                Ui.margin(this, top = 10)
            )
            chatContainer.addView(welcome, Ui.margin(this, top = 4))
            return
        }

        messages.forEach { msg ->
            if (msg.role == "user") {
                val wrap = Ui.row(this).apply { gravity = Gravity.END }
                val bubble = Ui.column(this).apply {
                    background = Ui.background(Color.rgb(225, 244, 237), d(14))
                    setPadding(d(14), d(10), d(14), d(10))
                }
                bubble.addView(Ui.text(this, msg.text, 14f, Ui.ink).apply { setTextIsSelectable(true) })
                wrap.addView(bubble, LinearLayout.LayoutParams(-2, -2).apply { marginStart = d(40) })
                chatContainer.addView(wrap, Ui.margin(this, top = 10))
            } else {
                val card = Ui.column(this).apply {
                    background = Ui.background(if (msg.isError) Color.rgb(253, 239, 238) else Color.WHITE, d(16))
                    setPadding(d(16), d(14), d(16), d(14))
                }
                val titleLabel = if (msg.isError) "提示" else "AI 助手"
                val titleColor = if (msg.isError) 0xffb84b3b.toInt() else Ui.teal
                card.addView(Ui.text(this, titleLabel, 12f, titleColor, true))
                card.addView(
                    Ui.text(this, msg.text, 14f, Ui.ink).apply { setTextIsSelectable(true) },
                    Ui.margin(this, top = 6)
                )
                msg.parameters?.let { card.addView(buildParametersCard(it), Ui.margin(this, top = 10)) }
                if (msg.meta.isNotBlank()) {
                    card.addView(Ui.text(this, msg.meta, 11f, Ui.muted), Ui.margin(this, top = 8))
                }
                chatContainer.addView(card, Ui.margin(this, top = 10).apply { marginEnd = d(16) })
            }
        }

        val currentJob = activeJob
        if (currentJob != null || busyRequest) {
            val runningCard = Ui.row(this).apply {
                background = Ui.background(Color.WHITE, d(16))
                setPadding(d(16), d(14), d(16), d(14))
            }
            val spinner = ProgressBar(this).apply {
                indeterminateTintList = ColorStateList.valueOf(Ui.teal)
            }
            runningCard.addView(spinner, LinearLayout.LayoutParams(d(24), d(24)))
            val infoCol = Ui.column(this).apply { setPadding(d(12), 0, 0, 0) }
            val stageText = currentJob?.stageLabel?.ifBlank { "正在处理…" } ?: "正在提交问题…"
            infoCol.addView(Ui.text(this, stageText, 14f, Ui.ink, true))
            val sec = currentJob?.elapsedSeconds?.toInt() ?: 0
            infoCol.addView(Ui.text(this, "已等待 $sec 秒", 12f, Ui.muted), Ui.margin(this, top = 3))
            runningCard.addView(infoCol, LinearLayout.LayoutParams(0, -2, 1f))
            chatContainer.addView(runningCard, Ui.margin(this, top = 10))
        }

        chatScroll.post { chatScroll.fullScroll(View.FOCUS_DOWN) }
    }

    private fun buildParametersCard(p: ModelParameters): View {
        val box = Ui.column(this).apply {
            background = Ui.background(Ui.paper, d(12))
            setPadding(d(12), d(10), d(12), d(10))
            tag = "ai_parameters_card"
        }
        box.addView(Ui.text(this, "${p.name}（${p.kindLabel()}）", 13f, Ui.ink, true))
        val lines = buildString {
            append("XYZ 尺寸：").append(p.dimensionsText()).append('\n')
            append(String.format(Locale.US, "高度（%s 轴）：%.2f mm", p.heightAxis.uppercase(Locale.US), p.heightMm)).append('\n')
            append(String.format(Locale.US, "点数 / 面数：%,d / %,d", p.vertices, p.faces)).append('\n')
            append("原文件：").append(p.fileName).append("（").append(Ui.bytes(p.fileSizeBytes)).append("）\n")
            append("边拓扑：").append(p.topologySummary())
        }
        box.addView(Ui.text(this, lines, 12f, Ui.ink).apply { setTextIsSelectable(true) }, Ui.margin(this, top = 6))
        return box
    }

    private fun toast(message: String) {
        if (!destroyed) ToastHelper.show(this, message)
    }
}

private object ToastHelper {
    fun show(activity: Activity, message: String) {
        android.widget.Toast.makeText(activity, message, android.widget.Toast.LENGTH_LONG).show()
    }
}
