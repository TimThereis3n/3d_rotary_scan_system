package com.rotaryscan.companion

import android.app.*
import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.*
import android.os.*
import android.text.TextUtils
import android.view.*
import android.widget.*
import com.rotaryscan.companion.Ui.insets
import org.json.JSONObject
import java.io.File
import java.util.Locale
import kotlin.math.cos
import kotlin.math.sin

class ViewerActivity:Activity() {
    private enum class ActiveDock { NONE, MEASURE, SLICE, COMPARE }

    private lateinit var surface:ModelSurface
    private lateinit var overlay:ViewerOverlayView
    private lateinit var status:TextView
    private lateinit var controls:LinearLayout
    private lateinit var stage:FrameLayout
    private lateinit var comparePill:TextView

    private var measureDock:LinearLayout?=null
    private var measureReadout:TextView?=null
    private var sliceDock:LinearLayout?=null
    private var sliceCoord:TextView?=null
    private var sliceSeek:SeekBar?=null
    private var sliceAxisButtons:List<TextView> = emptyList()
    private var sliceInvertButton:TextView?=null
    private var compareDock:LinearLayout?=null
    private var compareTitle:TextView?=null
    private var compareModeButtons:List<TextView> = emptyList()
    private var compareTintButton:TextView?=null
    private var compareAlphaValue:TextView?=null
    private var compareAlphaSeek:SeekBar?=null

    private var activeDock=ActiveDock.NONE
    private var geometry:Geometry?=null
    private var healthReport:MeshHealthReport?=null
    private var healthForGeometry:Geometry?=null
    private var healthRunning=false
    private var model:JSONObject?=null
    private var modelKey:String?=null
    private var comparisonName:String?=null
    private var demo=false
    private var destroyed=false
    private var sharing=false
    private var sharingDialog:AlertDialog?=null
    private var optionSheet:ViewerSheet?=null
    private var loadingToken=0

    private val measurements=mutableListOf<MeasurementRecord>()
    private var pendingStartMm:FloatArray?=null
    private var activePreviewMm:FloatArray?=null

    private val dockBgColor=Color.argb(226,12,26,34)
    private val dockChipColor=Color.argb(215,31,55,67)
    private val dockMutedText=Color.rgb(180,205,213)

    override fun onCreate(state:Bundle?) {
        super.onCreate(state)
        val root=Ui.column(this).apply{setBackgroundColor(Color.rgb(12,22,29))}
        val header=Ui.row(this).apply{setPadding(d(16),d(12),d(16),d(12))}
        header.addView(Ui.button(this,"‹ 返回") {finish()})
        val title=Ui.column(this).apply{setPadding(d(14),0,0,0)}
        val titleText=Ui.text(this,"三维查看",18f,Color.WHITE,true)
        titleText.maxLines=1;titleText.ellipsize=TextUtils.TruncateAt.END
        title.addView(titleText)
        header.addView(title,LinearLayout.LayoutParams(0,-2,1f));root.addView(header)

        surface=ModelSurface(this)
        overlay=ViewerOverlayView(this).apply{surface=this@ViewerActivity.surface}
        stage=FrameLayout(this)
        stage.addView(surface,FrameLayout.LayoutParams(-1,-1))
        stage.addView(overlay,FrameLayout.LayoutParams(-1,-1))

        comparePill=Ui.text(this,"",12f,Ui.ink,true).apply {
            background=Ui.background(Color.argb(232,254,243,199),d(14))
            setPadding(d(12),d(6),d(12),d(6))
            maxLines=1;ellipsize=TextUtils.TruncateAt.END
            visibility=View.GONE
            isClickable=true;isFocusable=true
            setOnClickListener { showDock(ActiveDock.COMPARE) }
        }
        stage.addView(comparePill,FrameLayout.LayoutParams(-2,-2,Gravity.TOP or Gravity.CENTER_HORIZONTAL).apply {
            topMargin=d(10);marginStart=d(16);marginEnd=d(16)
        })

        val loading=Ui.column(this).apply { gravity=Gravity.CENTER;setPadding(d(24),d(20),d(24),d(20));tag="viewer_loading" }
        loading.addView(ProgressBar(this).apply { indeterminateTintList=ColorStateList.valueOf(Ui.mint) },LinearLayout.LayoutParams(d(32),d(32)))
        val loadingText=Ui.text(this,"正在读取模型…",14f,Color.WHITE).apply { gravity=Gravity.CENTER;tag="viewer_loading_message" }
        loading.addView(loadingText,Ui.margin(this,top=14))
        stage.addView(loading,FrameLayout.LayoutParams(-1,-2,Gravity.CENTER))

        val preferences=getSharedPreferences("guidance",MODE_PRIVATE)
        if(!preferences.getBoolean("gesture_seen",false)) {
            val hint=Ui.column(this).apply{background=Ui.background(Color.rgb(226,244,237),d(16));setPadding(d(18),d(12),d(18),d(8));tag="gesture_hint"}
            hint.addView(Ui.text(this,"单指旋转 · 双指缩放和平移",13f,Ui.ink,true))
            hint.addView(Ui.link(this,"知道了") {preferences.edit().putBoolean("gesture_seen",true).apply();stage.removeView(hint)}.apply{tag="dismiss_gesture"})
            stage.addView(hint,FrameLayout.LayoutParams(-2,-2,Gravity.TOP or Gravity.CENTER_HORIZONTAL).apply{topMargin=d(14);marginStart=d(16);marginEnd=d(16)})
        }

        buildDocks()
        root.addView(stage,LinearLayout.LayoutParams(-1,0,1f))

        val panel=Ui.column(this).apply{setPadding(d(14),d(12),d(14),d(14))}
        status=Ui.text(this,"正在读取模型…",12f,dockMutedText).apply {
            maxLines=1;ellipsize=TextUtils.TruncateAt.END
        }
        panel.addView(status)
        controls=Ui.row(this)
        val horizontal=HorizontalScrollView(this).apply{isHorizontalScrollBarEnabled=false;addView(controls)}
        panel.addView(horizontal,Ui.margin(this,top=10))
        root.addView(panel)

        wireSurfaceCallbacks()
        setContentView(root);insets(root,true)

        demo=intent.getBooleanExtra("demo",false)
        val repo=ModelRepository.get(this)
        try {
            val file:File?=if(demo)null else {
                val key=intent.getStringExtra("key") ?: throw IllegalArgumentException("模型编号缺失")
                val filename=intent.getStringExtra("filename") ?: throw IllegalArgumentException("模型文件缺失")
                require(ModelRepository.safeKey(key) && filename in listOf("preview.scn","original.ply","original.stl")) {"无效模型路径"}
                modelKey=key
                model=repo.library().find{it.optString("local_key")==key}
                File(File(repo.root,key),filename)
            }
            titleText.text=if(demo)"曲面演示 · 合成点云" else model?.optString("local_name",model?.optString("name") ?: "模型") ?: "模型"
            val loadingMessage=if((file?.length() ?: 0)>=2L*1024*1024)"正在读取较大文件，请耐心等待" else "正在读取模型…"
            loadingText.text=loadingMessage
            repo.executor.execute {
                try {
                    val result=if(demo)GeometryReader.demo() else GeometryReader.read(requireNotNull(file))
                    runOnUiThread {
                        if(!destroyed) {
                            geometry=result
                            healthReport=null
                            healthForGeometry=null
                            surface.setGeometry(result) {
                                if(!destroyed) { loading.visibility=View.GONE;surface.contentDescription="三维模型已加载" }
                            }
                            updateStatusLine(file)
                            toolbar(result.mesh)
                        }
                    }
                    if(!demo && file?.isFile==true && File(file.parentFile,"model.json").isFile && !File(file.parentFile,"thumbnail.png").isFile) {
                        try { ModelThumbnail.write(result,requireNotNull(file.parentFile));repo.notifyChange() } catch(_:Exception) { /* The model remains viewable without a thumbnail. */ }
                    }
                }catch(e:Exception){runOnUiThread{if(!destroyed){loading.visibility=View.GONE;status.text="模型读取失败：${e.message}";AlertDialog.Builder(this).setTitle("无法查看此模型").setMessage(e.message).setPositiveButton("返回"){_,_->finish()}.show()}}}
            }
        }catch(e:Exception){status.text=e.message;finish()}
    }

    private fun wireSurfaceCallbacks() {
        surface.onMeasureDrag={ tx,ty,hit ->
            runOnUiThread {
                if(!destroyed && surface.measureMode) {
                    activePreviewMm=hit?.sourceMm
                    syncMeasurements()
                    overlay.updateLoupe(true,tx,ty,hit)
                    updateMeasureDockText()
                }
            }
        }
        surface.onMeasureCommit={ hit ->
            runOnUiThread {
                if(!destroyed) {
                    overlay.clearLoupe()
                    if(surface.measureMode && hit!=null) {
                        val start=pendingStartMm
                        if(start==null) {
                            pendingStartMm=hit.sourceMm.copyOf()
                            activePreviewMm=null
                        } else {
                            measurements.add(MeasurementRecord(start,hit.sourceMm.copyOf()))
                            pendingStartMm=null
                            activePreviewMm=null
                        }
                    } else {
                        activePreviewMm=null
                    }
                    syncMeasurements()
                    updateMeasureDockText()
                }
            }
        }
        surface.onViewTransformChanged={
            if(!destroyed) overlay.postInvalidateOnAnimation()
        }
    }

    private fun buildDocks() {
        // 1. Measure dock
        val mDock=Ui.column(this).apply {
            background=Ui.background(dockBgColor,d(16))
            setPadding(d(14),d(10),d(14),d(10))
            visibility=View.GONE
        }
        val mReadout=Ui.text(this,"单指按住拖动瞄准选点，双指缩放平移",12f,Color.WHITE,true).apply {
            maxLines=2;ellipsize=TextUtils.TruncateAt.END
        }
        mDock.addView(mReadout)
        val mActions=Ui.row(this)
        mActions.addView(dockChip("撤销",false) {
            if(pendingStartMm!=null) pendingStartMm=null
            else if(measurements.isNotEmpty()) measurements.removeAt(measurements.lastIndex)
            activePreviewMm=null
            overlay.clearLoupe()
            syncMeasurements()
            updateMeasureDockText()
        },LinearLayout.LayoutParams(0,-2,1f).apply{marginEnd=d(8)})
        mActions.addView(dockChip("清空",false) {
            measurements.clear()
            pendingStartMm=null
            activePreviewMm=null
            overlay.clearLoupe()
            syncMeasurements()
            updateMeasureDockText()
        },LinearLayout.LayoutParams(0,-2,1f).apply{marginEnd=d(8)})
        mActions.addView(dockChip("完成",true) {
            exitMeasureMode()
        },LinearLayout.LayoutParams(0,-2,1f))
        mDock.addView(mActions,Ui.margin(this,top=8))
        measureDock=mDock;measureReadout=mReadout
        stage.addView(mDock,dockLayoutParams())

        // 2. Slice dock
        val sDock=Ui.column(this).apply {
            background=Ui.background(dockBgColor,d(16))
            setPadding(d(14),d(10),d(14),d(10))
            visibility=View.GONE
        }
        val sHeader=Ui.row(this)
        sHeader.addView(Ui.text(this,"实时剖面切片",13f,Color.WHITE,true))
        val sCoord=Ui.text(this,"",12f,Ui.mint,true).apply {
            gravity=Gravity.END
        }
        sHeader.addView(sCoord,LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(8);marginEnd=d(10)})
        sHeader.addView(Ui.text(this,"关闭剖切",12f,Color.rgb(252,165,165),true).apply {
            setPadding(d(8),d(4),d(4),d(4));isClickable=true;isFocusable=true
            setOnClickListener {
                surface.clipState=surface.clipState.copy(enabled=false)
                surface.requestRender()
                showDock(ActiveDock.NONE)
            }
        })
        sDock.addView(sHeader)

        val axisRow=Ui.row(this)
        val axisNames=listOf("X 轴","Y 轴","Z 轴")
        val axisBtns=axisNames.mapIndexed { idx,label ->
            dockChip(label,surface.clipState.axis==idx) {
                surface.clipState=surface.clipState.copy(enabled=true,axis=idx)
                surface.requestRender()
                refreshSliceDock()
            }.also { btn ->
                axisRow.addView(btn,LinearLayout.LayoutParams(0,-2,1f).apply{marginEnd=d(6)})
            }
        }
        val invBtn=dockChip("反转",surface.clipState.inverted) {
            surface.clipState=surface.clipState.copy(enabled=true,inverted=!surface.clipState.inverted)
            surface.requestRender()
            refreshSliceDock()
        }
        axisRow.addView(invBtn,LinearLayout.LayoutParams(0,-2,1f))
        sDock.addView(axisRow,Ui.margin(this,top=8))

        val sSeek=SeekBar(this).apply {
            max=1000
            progress=(surface.clipState.fraction*1000f).toInt().coerceIn(0,1000)
            progressTintList=ColorStateList.valueOf(Ui.mint)
            thumbTintList=ColorStateList.valueOf(Ui.mint)
            progressBackgroundTintList=ColorStateList.valueOf(Color.argb(120,180,205,213))
            contentDescription="剖面切片位置"
            setOnSeekBarChangeListener(object:SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(seekBar:SeekBar?,progress:Int,fromUser:Boolean) {
                    val frac=progress/1000f
                    if(fromUser) {
                        surface.clipState=surface.clipState.copy(enabled=true,fraction=frac)
                        surface.requestRender()
                    }
                    updateSliceCoordText()
                }
                override fun onStartTrackingTouch(seekBar:SeekBar?) {}
                override fun onStopTrackingTouch(seekBar:SeekBar?) {}
            })
        }
        sDock.addView(sSeek,Ui.margin(this,top=6))
        sliceDock=sDock;sliceCoord=sCoord;sliceSeek=sSeek;sliceAxisButtons=axisBtns;sliceInvertButton=invBtn
        stage.addView(sDock,dockLayoutParams())

        // 3. Compare dock
        val cDock=Ui.column(this).apply {
            background=Ui.background(dockBgColor,d(16))
            setPadding(d(14),d(10),d(14),d(10))
            visibility=View.GONE
        }
        val cHeader=Ui.row(this)
        val cTitle=Ui.text(this,"双模型对比",13f,Color.WHITE,true).apply {
            maxLines=1;ellipsize=TextUtils.TruncateAt.END
        }
        cHeader.addView(cTitle,LinearLayout.LayoutParams(0,-2,1f).apply{marginEnd=d(8)})
        val cTint=dockChip("双色",surface.compareDistinctColors) {
            surface.compareDistinctColors=!surface.compareDistinctColors
            surface.requestRender()
            refreshCompareDock()
        }
        cHeader.addView(cTint,LinearLayout.LayoutParams(-2,-2).apply{marginEnd=d(8)})
        cHeader.addView(Ui.text(this,"退出对比",12f,Color.rgb(252,165,165),true).apply {
            setPadding(d(6),d(4),d(2),d(4));isClickable=true;isFocusable=true
            setOnClickListener { exitCompareMode() }
        })
        cDock.addView(cHeader)

        val cModeRow=Ui.row(this)
        val modes=listOf(
            "双色叠加" to CompareDisplayMode.OVERLAY,
            "仅主模型" to CompareDisplayMode.PRIMARY_ONLY,
            "仅对比" to CompareDisplayMode.SECONDARY_ONLY
        )
        val cBtns=modes.mapIndexed { idx,(label,mode) ->
            dockChip(label,surface.compareMode==mode) {
                surface.compareMode=mode
                surface.requestRender()
                refreshCompareDock()
            }.also { btn ->
                cModeRow.addView(btn,LinearLayout.LayoutParams(0,-2,1f).apply {
                    if(idx<modes.lastIndex) marginEnd=d(6)
                })
            }
        }
        cDock.addView(cModeRow,Ui.margin(this,top=8))

        val alphaRow=Ui.row(this)
        alphaRow.addView(Ui.text(this,"对比透明度",12f,dockMutedText))
        val cAlphaVal=Ui.text(this,"",12f,Ui.mint,true).apply{gravity=Gravity.END}
        alphaRow.addView(cAlphaVal,LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(8)})
        cDock.addView(alphaRow,Ui.margin(this,top=8))

        val cSeek=SeekBar(this).apply {
            max=900
            progress=((surface.compareAlpha-0.1f)*1000f).toInt().coerceIn(0,900)
            progressTintList=ColorStateList.valueOf(Ui.mint)
            thumbTintList=ColorStateList.valueOf(Ui.mint)
            progressBackgroundTintList=ColorStateList.valueOf(Color.argb(120,180,205,213))
            contentDescription="对比透明度"
            setOnSeekBarChangeListener(object:SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(seekBar:SeekBar?,progress:Int,fromUser:Boolean) {
                    val alpha=0.1f+progress/1000f
                    cAlphaVal.text="${(alpha*100f).toInt()}%"
                    if(fromUser) {
                        surface.compareAlpha=alpha
                        surface.requestRender()
                    }
                }
                override fun onStartTrackingTouch(seekBar:SeekBar?) {}
                override fun onStopTrackingTouch(seekBar:SeekBar?) {}
            })
        }
        cDock.addView(cSeek,Ui.margin(this,top=2))
        compareDock=cDock;compareTitle=cTitle;compareModeButtons=cBtns;compareTintButton=cTint
        compareAlphaValue=cAlphaVal;compareAlphaSeek=cSeek
        stage.addView(cDock,dockLayoutParams())
    }

    private fun dockLayoutParams()=FrameLayout.LayoutParams(-1,-2,Gravity.BOTTOM).apply {
        marginStart=d(12);marginEnd=d(12);bottomMargin=d(10)
    }

    private fun dockChip(label:String,selected:Boolean,action:()->Unit)=TextView(this).apply {
        text=label;textSize=12f;setTypeface(null,Typeface.BOLD);gravity=Gravity.CENTER
        styleDockChip(this,selected)
        setPadding(d(10),d(7),d(10),d(7))
        isClickable=true;isFocusable=true
        setOnClickListener { action() }
    }

    private fun styleDockChip(view:TextView,selected:Boolean) {
        view.setTextColor(if(selected)Ui.ink else Color.rgb(224,238,242))
        view.background=Ui.background(if(selected)Ui.mint else dockChipColor,d(10))
    }

    private fun showDock(dock:ActiveDock) {
        if(activeDock==ActiveDock.MEASURE && dock!=ActiveDock.MEASURE) {
            surface.measureMode=false
            overlay.measureMode=false
            overlay.clearLoupe()
            activePreviewMm=null
            syncMeasurements()
        }
        activeDock=dock
        measureDock?.visibility=if(dock==ActiveDock.MEASURE)View.VISIBLE else View.GONE
        sliceDock?.visibility=if(dock==ActiveDock.SLICE)View.VISIBLE else View.GONE
        compareDock?.visibility=if(dock==ActiveDock.COMPARE)View.VISIBLE else View.GONE
        when(dock) {
            ActiveDock.MEASURE -> {
                surface.measureMode=true
                overlay.measureMode=true
                updateMeasureDockText()
            }
            ActiveDock.SLICE -> {
                surface.clipState=surface.clipState.copy(enabled=true)
                surface.requestRender()
                refreshSliceDock()
            }
            ActiveDock.COMPARE -> refreshCompareDock()
            ActiveDock.NONE -> {}
        }
    }

    private fun exitMeasureMode() {
        surface.measureMode=false
        overlay.measureMode=false
        overlay.clearLoupe()
        activePreviewMm=null
        syncMeasurements()
        showDock(ActiveDock.NONE)
    }

    private fun exitCompareMode() {
        comparisonName=null
        comparePill.visibility=View.GONE
        surface.setComparisonGeometry(null)
        updateStatusLine()
        if(activeDock==ActiveDock.COMPARE) showDock(ActiveDock.NONE)
    }

    private fun syncMeasurements() {
        surface.setMeasurements(measurements,pendingStartMm,activePreviewMm)
        overlay.updateMeasurements(measurements,pendingStartMm,activePreviewMm)
    }

    private fun updateMeasureDockText() {
        val readout=measureReadout ?: return
        val start=pendingStartMm
        val preview=activePreviewMm
        readout.text=when {
            start!=null && preview!=null -> {
                val rec=MeasurementRecord(start,preview)
                String.format(Locale.US,"当前预览 %.2f mm  (ΔX %.2f · ΔY %.2f · ΔZ %.2f)",rec.distanceMm,rec.dxMm,rec.dyMm,rec.dzMm)
            }
            start!=null -> "已锁定 P1 · 单指拖动瞄准 P2，双指缩放平移"
            measurements.isNotEmpty() -> {
                val last=measurements.last()
                String.format(Locale.US,"最新 %.2f mm  (ΔX %.2f · ΔY %.2f · ΔZ %.2f)",last.distanceMm,last.dxMm,last.dyMm,last.dzMm)
            }
            else -> "单指按住拖动瞄准选点，双指缩放平移"
        }
    }

    private fun refreshSliceDock() {
        val clip=surface.clipState
        sliceAxisButtons.forEachIndexed { idx,btn -> styleDockChip(btn,clip.axis==idx) }
        sliceInvertButton?.let { styleDockChip(it,clip.inverted) }
        sliceSeek?.let { seek ->
            val target=(clip.fraction*1000f).toInt().coerceIn(0,1000)
            if(seek.progress!=target) seek.progress=target
        }
        updateSliceCoordText()
    }

    private fun updateSliceCoordText() {
        val label=sliceCoord ?: return
        val bounds=surface.activeBounds() ?: geometry?.bounds
        val clip=surface.clipState
        val axisLetter=when(clip.axis) { 0->"X"; 2->"Z"; else->"Y" }
        val dir=if(clip.inverted)"≥" else "≤"
        label.text=if(bounds!=null) {
            String.format(Locale.US,"%s %s %.2f mm",axisLetter,dir,clip.planeMm(bounds))
        } else {
            String.format(Locale.US,"%s %s %.0f%%",axisLetter,dir,clip.fraction*100f)
        }
    }

    private fun refreshCompareDock() {
        compareTitle?.text="对比 · ${comparisonName ?: "未加载"}"
        val mode=surface.compareMode
        compareModeButtons.forEachIndexed { idx,btn ->
            val active=(idx==0 && mode==CompareDisplayMode.OVERLAY) ||
                (idx==1 && mode==CompareDisplayMode.PRIMARY_ONLY) ||
                (idx==2 && mode==CompareDisplayMode.SECONDARY_ONLY)
            styleDockChip(btn,active)
        }
        compareTintButton?.let { styleDockChip(it,surface.compareDistinctColors) }
        compareAlphaValue?.text="${(surface.compareAlpha*100f).toInt()}%"
        compareAlphaSeek?.let { seek ->
            val target=((surface.compareAlpha-0.1f)*1000f).toInt().coerceIn(0,900)
            if(seek.progress!=target) seek.progress=target
        }
    }

    private fun updateStatusLine(sourceFile:File?=null) {
        val result=geometry ?: return
        val kind=if(result.mesh && sourceFile?.extension=="scn")"网格抽样预览" else if(result.mesh)"完整网格" else "点云"
        val dimensions=formatDimensions(result)
        val compareSuffix=comparisonName?.let{" · 对比：$it"} ?: ""
        status.text="$kind · $dimensions mm${if(demo)" · 演示" else ""}$compareSuffix"
    }

    private fun formatDimensions(result:Geometry):String {
        val bounds=model?.optJSONArray("bounds_mm")
        return (0..2).joinToString(" × ") { i ->
            val v=if(bounds!=null) bounds.getJSONArray(1).getDouble(i)-bounds.getJSONArray(0).getDouble(i) else result.dimensions[i].toDouble()
            String.format(Locale.US,"%.2f",v)
        }
    }

    private fun toolbar(mesh:Boolean) {
        controls.removeAllViews()
        fun control(label:String,tag:String,primary:Boolean=false,action:()->Unit) {
            val btn=Ui.button(this,label,primary,action).apply {
                this.tag=tag
                contentDescription=label
                maxLines=1
                setPadding(d(12),d(11),d(12),d(11))
            }
            controls.addView(btn,LinearLayout.LayoutParams(-2,-2).apply{marginEnd=d(8)})
        }
        control("复位","viewer_reset"){surface.reset()}
        control("显示","viewer_display") {displaySettings(mesh)}
        control("工具","viewer_tools") {toolsMenu(mesh)}
        val repo=ModelRepository.get(this)
        val record=model
        val connected=repo.device
        val remoteId=record?.optString("id")
        if(!demo && record!=null && connected!=null && remoteId!=null && remoteId.matches(Regex("[a-f0-9]{24}")) && record.optString("device_id")==connected.id) {
            control("✦ AI 助手","viewer_ai",primary=true) {
                startActivity(
                    Intent(this,AiAssistantActivity::class.java)
                        .putExtra("model_id",remoteId)
                        .putExtra("model_name",record.optString("local_name",record.optString("name")))
                )
            }
        }
        control("更多","viewer_more") {
            sheet("更多") {panel->
                panel.action("分享模型","share"){shareOriginal()}
                panel.action("保存当前视图","capture"){capture()}
                panel.action("模型信息","info"){modelInfo()}
                panel.action("操作帮助","info"){gestureHelp()}
            }
        }
    }

    private fun sheet(title:String,content:(ViewerSheet)->Unit) {
        optionSheet?.dismiss()
        val panel=ViewerSheet(this,title)
        optionSheet=panel
        panel.setOnDismissListener{if(optionSheet===panel)optionSheet=null}
        content(panel);panel.show()
    }

    private fun colorModeLabel(mode:ColorMode):String=when(mode) {
        ColorMode.ORIGINAL -> "原始颜色"
        ColorMode.HEIGHT_Y -> "高度着色（Y）"
        ColorMode.HEIGHT_Z -> "高度着色（Z）"
        ColorMode.SCIENTIFIC_TURBO -> "科学伪彩（Turbo）"
        ColorMode.MONOCHROME -> "单色"
    }

    private fun meshStyleLabel(style:MeshStyle):String=when(style) {
        MeshStyle.SOLID -> "实体"
        MeshStyle.WIREFRAME -> "线框"
        MeshStyle.SOLID_WIREFRAME -> "实体+线框"
        MeshStyle.ZEBRA -> "光学斑马纹"
    }

    private fun displaySettings(mesh:Boolean) {
        sheet("显示") {panel->
            panel.action("颜色","color",colorModeLabel(surface.colorMode)) {
                sheet("颜色") {colors->
                    val options=listOf(
                        ColorMode.ORIGINAL to "原始颜色",
                        ColorMode.HEIGHT_Y to "高度着色（Y）",
                        ColorMode.HEIGHT_Z to "高度着色（Z）",
                        ColorMode.SCIENTIFIC_TURBO to "科学伪彩（Turbo）",
                        ColorMode.MONOCHROME to "单色"
                    )
                    options.forEach { (mode,label) ->
                        colors.action(label,"color",selected=surface.colorMode==mode) {
                            surface.colorMode=mode
                            surface.requestRender()
                        }
                    }
                }
            }
            if(!mesh) {
                panel.section("点云渲染")
                panel.toggle("EDL 立体轮廓阴影","edl","强化凹槽、边缘与深度层次",surface.edlEnabled) { checked ->
                    surface.edlEnabled=checked
                    surface.requestRender()
                }
                panel.slider("EDL 强度",0.4f,3.0f,surface.edlStrength,{String.format(Locale.US,"%.2f",it)}) { value ->
                    surface.edlStrength=value
                    surface.requestRender()
                }
                panel.slider("点大小",1.0f,8.0f,surface.pointSizePx,{String.format(Locale.US,"%.1f px",it)}) { value ->
                    surface.pointSizePx=value
                    surface.requestRender()
                }
            } else {
                panel.section("网格渲染")
                val styleIcon=if(surface.meshStyle==MeshStyle.ZEBRA)"zebra" else "mesh"
                panel.action("网格着色模式",styleIcon,meshStyleLabel(surface.meshStyle)) {
                    sheet("网格着色模式") {styles->
                        val options=listOf(
                            Triple(MeshStyle.SOLID,"实体","mesh"),
                            Triple(MeshStyle.WIREFRAME,"线框","mesh"),
                            Triple(MeshStyle.SOLID_WIREFRAME,"实体+线框","mesh"),
                            Triple(MeshStyle.ZEBRA,"光学斑马纹（Zebra）","zebra")
                        )
                        options.forEach { (style,label,icon) ->
                            styles.action(label,icon,selected=surface.meshStyle==style) {
                                surface.meshStyle=style
                                surface.requestRender()
                            }
                        }
                    }
                }
                val report=if(healthForGeometry===geometry) healthReport else null
                if(report!=null && !report.watertight) {
                    panel.toggle("高亮破洞与非流形边","health","琥珀色标出开放边，红色标出非流形边",surface.showDefects) { checked ->
                        surface.showDefects=checked
                        surface.requestRender()
                    }
                }
            }
            panel.section("辅助显示")
            panel.action("坐标轴","axes",if(surface.axes)"已开启" else "已关闭") {
                surface.axes=!surface.axes
                surface.requestRender()
            }
            panel.action("标准视角","view") {
                sheet("标准视角") {views->
                    listOf("正面" to "front","侧面" to "side","顶部" to "top","等轴测" to "iso").forEach { (label,preset) ->
                        views.action(label,"view") { surface.setViewPreset(preset) }
                    }
                }
            }
        }
    }

    private fun toolsMenu(mesh:Boolean) {
        sheet("工具") {panel->
            val measureStatus=when {
                surface.measureMode -> "进行中"
                measurements.isNotEmpty() -> "${measurements.size} 条"
                else -> null
            }
            panel.action("三维测距（mm）","measure",measureStatus) {
                showDock(ActiveDock.MEASURE)
            }
            panel.action("实时剖面切片（X / Y / Z）","clip",if(surface.clipState.enabled)"已开启" else null) {
                showDock(ActiveDock.SLICE)
            }
            val healthStatus=when {
                !mesh -> "仅网格"
                healthForGeometry===geometry && healthReport!=null -> if(healthReport!!.watertight)"水密闭合" else "发现缺陷"
                else -> null
            }
            panel.action("3D 打印体检","health",healthStatus) {
                runMeshHealthCheck(mesh)
            }
            panel.action("双模型叠加对比（A/B）","compare",if(comparisonName!=null)"对比中" else null) {
                openComparePicker()
            }
        }
    }

    private fun runMeshHealthCheck(mesh:Boolean) {
        val result=geometry ?: return
        if(!mesh) {
            sheet("3D 打印体检") {panel->
                panel.statusBanner("当前为点云模型","3D 打印水密性与体积计算仅适用于三角网格模型（PLY 网格 / STL）。",false)
                panel.message("如需进行切片与打印评估，请先在桌面工作站重建为网格模型后再打开。")
                panel.primary("知道了")
            }
            return
        }
        val cached=healthReport
        if(healthForGeometry===result && cached!=null) {
            surface.setDefectOverlay(cached)
            showHealthReportSheet(cached,result)
            return
        }
        if(healthRunning) { toast("正在分析网格，请稍候…"); return }
        healthRunning=true
        toast("正在执行 3D 打印体检…")
        ModelRepository.get(this).executor.execute {
            val report=try { MeshAnalyzer.analyze(result) } catch(e:Exception) {
                runOnUiThread {
                    healthRunning=false
                    if(!destroyed) toast("体检失败：${e.message}")
                }
                return@execute
            }
            runOnUiThread {
                healthRunning=false
                if(!destroyed && geometry===result) {
                    healthReport=report
                    healthForGeometry=result
                    surface.setDefectOverlay(report)
                    showHealthReportSheet(report,result)
                }
            }
        }
    }

    private fun showHealthReportSheet(report:MeshHealthReport,result:Geometry) {
        sheet("3D 打印就绪度报告") {panel->
            val detail=if(report.watertight) {
                "所有边均被严格两个三角面共享，无破洞或非流形边。"
            } else {
                "检测到 ${report.holeLoopCount} 处开放破洞、${report.boundaryEdgeCount} 条边界边、${report.nonManifoldEdgeCount} 条非流形边。"
            }
            panel.statusBanner(report.statusHeadline,detail,report.watertight)
            panel.section("几何与耗材估算")
            panel.property("包围盒尺寸","${formatDimensions(result)} mm")
            panel.property("表面积",String.format(Locale.US,"%.2f cm²",report.surfaceAreaCm2))
            panel.property("体积",report.volumeCm3?.let{String.format(Locale.US,"%.2f cm³",it)} ?: "非闭合无法计算")
            panel.property("预估 PLA 耗材 (1.24 g/cm³)",report.estimatedPlaGrams?.let{String.format(Locale.US,"%.1f g",it)} ?: "非闭合无法计算")
            panel.section("拓扑检查")
            panel.property("顶点数 / 三角面数",String.format(Locale.US,"%,d / %,d",report.vertexCount,report.faceCount))
            panel.property("开放破洞回路","${report.holeLoopCount} 处")
            panel.property("边界边",String.format(Locale.US,"%,d 条",report.boundaryEdgeCount))
            panel.property("非流形边",String.format(Locale.US,"%,d 条",report.nonManifoldEdgeCount))
            if(!report.watertight) {
                panel.toggle("高亮破洞与非流形边","health","琥珀色标出破洞边界，红色标出非流形边",surface.showDefects) { checked ->
                    surface.showDefects=checked
                    surface.requestRender()
                }
            }
            panel.primary("分享至打印/其他应用") { shareOriginal() }
        }
    }

    private fun openComparePicker() {
        val repo=ModelRepository.get(this)
        val candidates=repo.library().mapNotNull { record ->
            val key=record.optString("local_key","")
            if(key.isBlank() || key==modelKey) return@mapNotNull null
            val localFile=repo.file(record,"original") ?: repo.file(record,"preview") ?: return@mapNotNull null
            val displayName=record.optString("local_name",record.optString("name","模型"))
            Triple(displayName,localFile,record)
        }
        sheet("双模型叠加对比（A/B）") {panel->
            panel.message("两个模型将按真实毫米（mm）坐标系共同归一化叠加，方便核对重建偏差或版本变化。")
            if(comparisonName!=null) {
                panel.action("退出当前对比","compare","当前：$comparisonName") { exitCompareMode() }
            }
            if(candidates.isNotEmpty()) {
                panel.section("本地模型")
                candidates.forEach { (name,file,_) ->
                    panel.action(name,"compare",file.extension.uppercase(Locale.US)) {
                        loadComparisonFile(name,file)
                    }
                }
            }
            if(demo || candidates.isEmpty()) {
                panel.section("快速演示")
                panel.action("演示偏移重建模型","compare","合成对比") {
                    loadDemoComparison()
                }
            }
        }
    }

    private fun loadComparisonFile(name:String,file:File) {
        val token=++loadingToken
        toast("正在读取对比模型：$name…")
        ModelRepository.get(this).executor.execute {
            try {
                val other=GeometryReader.read(file)
                runOnUiThread {
                    if(!destroyed && token==loadingToken) {
                        applyComparisonGeometry(name,other)
                    }
                }
            } catch(e:Exception) {
                runOnUiThread {
                    if(!destroyed && token==loadingToken) toast("对比模型读取失败：${e.message}")
                }
            }
        }
    }

    private fun loadDemoComparison() {
        val primary=geometry ?: return
        val token=++loadingToken
        ModelRepository.get(this).executor.execute {
            val other=buildDemoComparison(primary)
            runOnUiThread {
                if(!destroyed && token==loadingToken) {
                    applyComparisonGeometry("演示偏移重建",other)
                }
            }
        }
    }

    private fun buildDemoComparison(primary:Geometry):Geometry {
        val src=primary.vertices
        val out=src.copyOf()
        val shiftX=maxOf(primary.dimensions[0]*0.06f,1.5f)
        val shiftZ=maxOf(primary.dimensions[2]*0.04f,1.0f)
        val bounds=floatArrayOf(
            Float.POSITIVE_INFINITY,Float.POSITIVE_INFINITY,Float.POSITIVE_INFINITY,
            Float.NEGATIVE_INFINITY,Float.NEGATIVE_INFINITY,Float.NEGATIVE_INFINITY
        )
        val angle=0.06f
        val c=cos(angle); val s=sin(angle)
        for(i in 0 until primary.count) {
            val o=i*9
            val x=src[o]; val y=src[o+1]; val z=src[o+2]
            val nx=x*c-z*s+shiftX
            val ny=y+0.6f*sin(x*0.1f)
            val nz=x*s+z*c+shiftZ
            out[o]=nx; out[o+1]=ny; out[o+2]=nz
            out[o+3]=0.96f; out[o+4]=0.62f; out[o+5]=0.18f
            if(nx<bounds[0])bounds[0]=nx; if(ny<bounds[1])bounds[1]=ny; if(nz<bounds[2])bounds[2]=nz
            if(nx>bounds[3])bounds[3]=nx; if(ny>bounds[4])bounds[4]=ny; if(nz>bounds[5])bounds[5]=nz
        }
        return Geometry(out,primary.mesh,primary.sourceVertices,primary.sourceFaces,bounds,primary.indices?.copyOf())
    }

    private fun applyComparisonGeometry(name:String,other:Geometry) {
        comparisonName=name
        comparePill.text="A/B 对比中 · $name"
        comparePill.visibility=View.VISIBLE
        surface.compareMode=CompareDisplayMode.OVERLAY
        surface.setComparisonGeometry(other) {
            if(!destroyed) {
                updateSliceCoordText()
                overlay.invalidate()
            }
        }
        updateStatusLine()
        showDock(ActiveDock.COMPARE)
    }

    private fun modelInfo() {
        val result=geometry ?: return
        sheet("模型信息") {panel->
            panel.property("源点数",String.format(Locale.US,"%,d",model?.optInt("vertices",result.sourceVertices) ?: result.sourceVertices))
            panel.property("源面数",String.format(Locale.US,"%,d",model?.optInt("faces",result.sourceFaces) ?: result.sourceFaces))
            panel.property("显示顶点",String.format(Locale.US,"%,d",result.count))
            panel.property("单位","毫米")
        }
    }

    private fun gestureHelp() {
        sheet("操作帮助") {panel->
            panel.property("单指拖动","旋转视角")
            panel.property("双指张合","缩放")
            panel.property("双指一起拖动","平移")
            panel.property("测距模式单指拖动","放大镜精准选点（双指缩放平移）")
            panel.primary("知道了")
        }
    }

    private fun shareOriginal() {
        if(demo){sheet("这是演示模型"){panel->panel.message("演示用于体验查看器。请先在“我的模型”导入或接收自己的模型，再进行文件分享。");panel.primary("知道了")};return}
        val record=model ?: return
        val original=ModelRepository.get(this).file(record,"original")
        if(original==null){
            sheet("分享完整模型") {panel->
                panel.message("当前手机上是快速预览。接收完整模型后即可分享，已有预览会保留。")
                panel.primary("下载完整模型并分享"){downloadAndShare()}
            }
            return
        }
        try{ModelFileProvider.share(this,original,modelKey)}catch(e:Exception){toast(e.message ?: "分享失败")}
    }

    private fun downloadAndShare() {
        if(sharing)return
        val record=model ?: return
        val repo=ModelRepository.get(this)
        if(repo.device==null) {
            AlertDialog.Builder(this).setTitle("先连接扫描仪").setMessage("完整模型保存在原扫描仪上，连接后会继续这次分享。")
                .setNegativeButton("取消",null).setPositiveButton("去连接"){_,_->
                    startActivityForResult(Intent(this,MainActivity::class.java).putExtra("open_connection",true).putExtra("return_after_connection",true),301)
                }.show();return
        }
        val key=record.optString("local_key","")
        if(key!=repo.modelKey(record)) {
            AlertDialog.Builder(this).setTitle("需要连接原扫描仪").setMessage("这个模型来自另一台扫描仪。请连接模型来源的扫描仪后再分享。")
                .setNegativeButton("取消",null).setPositiveButton("选择扫描仪"){_,_->startActivityForResult(Intent(this,MainActivity::class.java).putExtra("open_connection",true).putExtra("return_after_connection",true),301)}.show();return
        }
        sharing=true
        val progress=ProgressBar(this)
        sharingDialog=AlertDialog.Builder(this).setTitle("正在接收完整模型").setMessage("接收并核验完成后，将自动打开分享。")
            .setView(progress).setCancelable(false).setNegativeButton("暂停"){_,_->repo.transfers.find{it.key==key && it.role=="original" && it.active}?.cancelled=true}.show()
        repo.download(record,"original"){file,error->
            sharing=false;sharingDialog?.dismiss();sharingDialog=null
            if(destroyed)return@download
            if(error==null && file!=null)ModelFileProvider.share(this,file,modelKey)
            else AlertDialog.Builder(this).setTitle("完整模型还没接收完成").setMessage(error ?: "请确认扫描仪连接后重试。")
                .setNegativeButton("稍后再试",null).setPositiveButton("继续接收并分享"){_,_->downloadAndShare()}.show()
        }
    }

    @Deprecated("Platform callback retained for dependency-free Activity")
    override fun onActivityResult(request:Int,result:Int,data:Intent?){super.onActivityResult(request,result,data);if(request==301 && result==RESULT_OK)downloadAndShare()}

    private fun capture() {
        if(geometry==null || surface.width<=0 || surface.height<=0)return
        val bitmap=Bitmap.createBitmap(surface.width,surface.height,Bitmap.Config.ARGB_8888)
        PixelCopy.request(surface,bitmap,{result->
            if(result==PixelCopy.SUCCESS && !destroyed) {
                // Burn projected 3D measurement badges on the main thread before async PNG encoding.
                val canvas=Canvas(bitmap)
                overlay.drawOnto(canvas)
                val watermark=if(demo)"SCAN COMPANION · 合成演示" else "SCAN COMPANION · mm"
                val paint=Paint(Paint.ANTI_ALIAS_FLAG).apply{color=Color.rgb(183,218,210);textSize=d(11).toFloat()}
                canvas.drawText(watermark,d(16).toFloat(),bitmap.height-d(16).toFloat(),paint)
                ModelRepository.get(this).executor.execute {
                    try {
                        val folder=File(cacheDir,"captures").apply{mkdirs()}
                        val file=File(folder,"capture-${System.currentTimeMillis()}.png")
                        file.outputStream().use{bitmap.compress(Bitmap.CompressFormat.PNG,100,it)}
                        runOnUiThread{if(!destroyed)ModelFileProvider.share(this,file)}
                    }catch(e:Exception){runOnUiThread{toast(e.message ?: "截图失败")}}
                    finally{bitmap.recycle()}
                }
            }else{bitmap.recycle();toast("视图尚未准备好，请稍后再试")}
        },Handler(Looper.getMainLooper()))
    }

    private fun d(value:Int)=Ui.dp(this,value)
    private fun toast(value:String){if(!destroyed)Toast.makeText(this,value,Toast.LENGTH_LONG).show()}
    override fun onResume(){super.onResume();if(::surface.isInitialized)surface.onResume()}
    override fun onPause(){if(::surface.isInitialized)surface.onPause();super.onPause()}
    override fun onDestroy(){
        destroyed=true
        if(::surface.isInitialized) {
            surface.onMeasureDrag=null
            surface.onMeasureCommit=null
            surface.onViewTransformChanged=null
        }
        optionSheet?.dismiss()
        sharingDialog?.dismiss()
        super.onDestroy()
    }
}
