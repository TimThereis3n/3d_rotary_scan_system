package com.rotaryscan.companion

import android.app.*
import android.content.Intent
import android.graphics.*
import android.os.*
import android.view.*
import android.widget.*
import com.rotaryscan.companion.Ui.insets
import org.json.JSONObject
import java.io.File

class ViewerActivity:Activity() {
    private lateinit var surface:ModelSurface
    private lateinit var status:TextView
    private lateinit var controls:LinearLayout
    private var geometry:Geometry?=null
    private var model:JSONObject?=null
    private var modelKey:String?=null
    private var demo=false
    private var destroyed=false
    private var sharing=false
    private var sharingDialog:AlertDialog?=null
    private var optionSheet:ViewerSheet?=null
    override fun onCreate(state:Bundle?) {
        super.onCreate(state)
        val root=Ui.column(this).apply{setBackgroundColor(Color.rgb(12,22,29))}
        val header=Ui.row(this).apply{setPadding(d(16),d(12),d(16),d(12))}
        header.addView(Ui.button(this,"‹ 返回") {finish()})
        val title=Ui.column(this).apply{setPadding(d(14),0,0,0)}
        val titleText=Ui.text(this,"三维查看",18f,Color.WHITE,true)
        titleText.maxLines=1;titleText.ellipsize=android.text.TextUtils.TruncateAt.END
        title.addView(titleText)
        header.addView(title,LinearLayout.LayoutParams(0,-2,1f));root.addView(header)
        surface=ModelSurface(this)
        val stage=FrameLayout(this)
        stage.addView(surface,FrameLayout.LayoutParams(-1,-1))
        val loading=Ui.column(this).apply { gravity=Gravity.CENTER;setPadding(d(24),d(20),d(24),d(20));tag="viewer_loading" }
        loading.addView(ProgressBar(this).apply { indeterminateTintList=android.content.res.ColorStateList.valueOf(Ui.mint) },LinearLayout.LayoutParams(d(32),d(32)))
        val loadingText=Ui.text(this,"正在读取模型…",14f,Color.WHITE).apply { gravity=Gravity.CENTER;tag="viewer_loading_message" }
        loading.addView(loadingText,Ui.margin(this,top=14))
        stage.addView(loading,FrameLayout.LayoutParams(-1,-2,Gravity.CENTER))
        root.addView(stage,LinearLayout.LayoutParams(-1,0,1f))
        val preferences=getSharedPreferences("guidance",MODE_PRIVATE)
        if(!preferences.getBoolean("gesture_seen",false)) {
            val hint=Ui.column(this).apply{background=Ui.background(Color.rgb(226,244,237),d(16));setPadding(d(18),d(12),d(18),d(8));tag="gesture_hint"}
            hint.addView(Ui.text(this,"单指旋转 · 双指缩放和平移",13f,Ui.ink,true))
            hint.addView(Ui.link(this,"知道了") {preferences.edit().putBoolean("gesture_seen",true).apply();stage.removeView(hint)}.apply{tag="dismiss_gesture"})
            stage.addView(hint,FrameLayout.LayoutParams(-2,-2,Gravity.TOP or Gravity.CENTER_HORIZONTAL).apply{topMargin=d(14);marginStart=d(16);marginEnd=d(16)})
        }
        val panel=Ui.column(this).apply{setPadding(d(18),d(14),d(18),d(16))}
        status=Ui.text(this,"正在读取模型…",12f,Color.rgb(180,205,213));panel.addView(status)
        controls=Ui.row(this)
        val horizontal=HorizontalScrollView(this).apply{isHorizontalScrollBarEnabled=false;addView(controls)}
        panel.addView(horizontal,Ui.margin(this,top=12))
        root.addView(panel)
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
                            geometry=result;surface.setGeometry(result) {
                                if(!destroyed) { loading.visibility=View.GONE;surface.contentDescription="三维模型已加载" }
                            }
                            val kind=if(result.mesh && file?.extension=="scn")"网格抽样预览" else if(result.mesh)"完整网格" else "点云"
                            val bounds=model?.optJSONArray("bounds_mm")
                            val dimensions=(0..2).joinToString(" × ") { i -> "%.2f".format(if(bounds!=null)bounds.getJSONArray(1).getDouble(i)-bounds.getJSONArray(0).getDouble(i) else result.dimensions[i].toDouble()) }
                            status.text="$kind · $dimensions mm${if(demo)" · 演示" else ""}"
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
    private fun toolbar(mesh:Boolean) {
        controls.removeAllViews()
        fun control(label:String,tag:String,primary:Boolean=false,action:()->Unit) {controls.addView(Ui.button(this,label,primary,action).apply{this.tag=tag},LinearLayout.LayoutParams(-2,-2).apply{marginEnd=d(10)})}
        control("复位","viewer_reset"){surface.reset()}
        control("显示","viewer_display") {displaySettings(mesh)}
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
    private fun displaySettings(mesh:Boolean) {
        sheet("显示") {panel->
            val color=if(surface.heightColor)"高度着色" else if(surface.monochrome)"单色" else "原始颜色"
            panel.action("颜色","color",color) {
                sheet("颜色") {colors->
                    listOf("原始颜色","高度着色（源 Y）","单色").forEachIndexed {index,label->
                        colors.action(label,"color",selected=index==(if(surface.heightColor)1 else if(surface.monochrome)2 else 0)) {
                            surface.monochrome=index==2;surface.heightColor=index==1;surface.requestRender()
                        }
                    }
                }
            }
            if(mesh)panel.action(if(surface.wireframe)"切换为实体" else "切换为线框","mesh") {surface.wireframe=!surface.wireframe;surface.requestRender()}
            panel.action("坐标轴","axes",if(surface.axes)"已开启" else "已关闭") {surface.axes=!surface.axes;surface.requestRender()}
            panel.action("标准视角","view") {
                sheet("标准视角") {views->
                    listOf("正面","侧面","顶部").forEachIndexed {index,label->
                        views.action(label,"view"){surface.reset();surface.pitch=if(index==2)89f else 0f;surface.yaw=if(index==1)90f else 0f;surface.requestRender()}
                    }
                }
            }
        }
    }
    private fun modelInfo() {
        val result=geometry ?: return
        sheet("模型信息") {panel->
            panel.property("源点数","%,d".format(model?.optInt("vertices",result.sourceVertices) ?: result.sourceVertices))
            panel.property("源面数","%,d".format(model?.optInt("faces",result.sourceFaces) ?: result.sourceFaces))
            panel.property("显示顶点","%,d".format(result.count))
            panel.property("单位","毫米")
        }
    }
    private fun gestureHelp() {
        sheet("操作帮助") {panel->
            panel.property("单指拖动","旋转")
            panel.property("双指张合","缩放")
            panel.property("双指一起拖动","平移")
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
                ModelRepository.get(this).executor.execute {
                    try {
                        val folder=File(cacheDir,"captures").apply{mkdirs()}
                        val file=File(folder,"capture-${System.currentTimeMillis()}.png")
                        val canvas=Canvas(bitmap)
                        val paint=Paint(Paint.ANTI_ALIAS_FLAG).apply{color=Color.rgb(183,218,210);textSize=d(11).toFloat()}
                        canvas.drawText(if(demo)"SCAN COMPANION · 合成演示" else "SCAN COMPANION · mm",d(16).toFloat(),bitmap.height-d(16).toFloat(),paint)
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
    override fun onDestroy(){destroyed=true;optionSheet?.dismiss();sharingDialog?.dismiss();super.onDestroy()}
}
