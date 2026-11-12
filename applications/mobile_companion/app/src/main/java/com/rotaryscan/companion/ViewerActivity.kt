package com.rotaryscan.companion

import android.app.*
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
    override fun onCreate(state:Bundle?) {
        super.onCreate(state)
        val root=Ui.column(this).apply{setBackgroundColor(Color.rgb(12,22,29))}
        val header=Ui.row(this).apply{setPadding(d(16),d(12),d(16),d(12))}
        header.addView(Ui.button(this,"‹ 返回") {finish()})
        val title=Ui.column(this).apply{setPadding(d(14),0,0,0)}
        val titleText=Ui.text(this,"三维查看",18f,Color.WHITE,true)
        title.addView(titleText);title.addView(Ui.text(this,"单指旋转 · 双指缩放 / 平移",10f,Color.rgb(155,183,191)))
        header.addView(title,LinearLayout.LayoutParams(0,-2,1f));root.addView(header)
        surface=ModelSurface(this)
        root.addView(surface,LinearLayout.LayoutParams(-1,0,1f))
        val panel=Ui.column(this).apply{setPadding(d(18),d(14),d(18),d(16))}
        status=Ui.text(this,"正在读取模型…",12f,Color.rgb(180,205,213));panel.addView(status)
        controls=Ui.row(this)
        val horizontal=HorizontalScrollView(this).apply{isHorizontalScrollBarEnabled=false;addView(controls)}
        panel.addView(horizontal,Ui.margin(this,top=12))
        val actions=Ui.row(this)
        actions.addView(Ui.button(this,"保存视图 / 分享",true) {capture()},LinearLayout.LayoutParams(0,-2,1f))
        actions.addView(Ui.button(this,"分享模型原件") {shareOriginal()},LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(10)})
        panel.addView(actions,Ui.margin(this,top=12));root.addView(panel)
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
            titleText.text=if(demo)"曲面演示 · 合成点云" else model?.optString("local_name",model?.optString("name","模型")) ?: "模型"
            repo.executor.execute {
                try {
                    val result=if(demo)GeometryReader.demo() else GeometryReader.read(requireNotNull(file))
                    runOnUiThread {
                        if(!destroyed) {
                            geometry=result;surface.setGeometry(result)
                            val kind=if(result.mesh && file?.extension=="scn")"网格抽样预览" else if(result.mesh)"完整网格" else "点云"
                            val source=model?.optInt("vertices",result.sourceVertices) ?: result.sourceVertices
                            val bounds=model?.optJSONArray("bounds_mm")
                            val dimensions=(0..2).joinToString(" × ") { i -> "%.2f".format(if(bounds!=null)bounds.getJSONArray(1).getDouble(i)-bounds.getJSONArray(0).getDouble(i) else result.dimensions[i].toDouble()) }
                            status.text="$kind · 源 %,d 点 · 显示 %,d 顶点\n$dimensions mm${if(demo)" · 非扫描数据" else ""}".format(source,result.count)
                            toolbar(result.mesh)
                        }
                    }
                }catch(e:Exception){runOnUiThread{if(!destroyed){status.text="模型读取失败：${e.message}";AlertDialog.Builder(this).setTitle("无法查看此模型").setMessage(e.message).setPositiveButton("返回"){_,_->finish()}.show()}}}
            }
        }catch(e:Exception){status.text=e.message;finish()}
    }
    private fun toolbar(mesh:Boolean) {
        controls.removeAllViews()
        fun control(label:String,action:()->Unit) {controls.addView(Ui.button(this,label,false,action),LinearLayout.LayoutParams(-2,-2).apply{marginEnd=d(8)})}
        control("视角") {
            AlertDialog.Builder(this).setTitle("标准视角").setItems(arrayOf("复位","正面","侧面","顶部")){_,which->
                surface.reset()
                when(which){1->{surface.pitch=0f;surface.yaw=0f};2->{surface.pitch=0f;surface.yaw=90f};3->{surface.pitch=89f;surface.yaw=0f}}
                surface.requestRender()
            }.show()
        }
        control("颜色"){
            AlertDialog.Builder(this).setTitle("显示颜色").setItems(arrayOf("原始颜色","高度着色（源 Y）","单色")){_,choice->
                surface.monochrome=choice==2;surface.heightColor=choice==1;surface.requestRender()
            }.show()
        }
        if(mesh)control("实体 / 线框"){surface.wireframe=!surface.wireframe;surface.requestRender()}
        else control("点大小"){surface.pointSize=if(surface.pointSize>=4f)1f else surface.pointSize+1f;surface.requestRender()}
        control("坐标轴"){surface.axes=!surface.axes;surface.requestRender()}
    }
    private fun shareOriginal() {
        if(demo){toast("演示是程序生成的点云，请先导入或下载模型原件");return}
        val record=model ?: return
        val original=ModelRepository.get(this).file(record,"original")
        if(original==null){toast("当前仅保存了轻量预览，请返回 Jetson 结果下载原件");return}
        try{ModelFileProvider.share(this,original,modelKey)}catch(e:Exception){toast(e.message ?: "分享失败")}
    }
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
    override fun onDestroy(){destroyed=true;super.onDestroy()}
}
