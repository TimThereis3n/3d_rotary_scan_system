package com.rotaryscan.companion

import android.app.*
import android.content.*
import android.graphics.Color
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.text.InputType
import android.view.*
import android.widget.*
import com.rotaryscan.companion.Ui.insets
import org.json.JSONObject
import java.io.File

class MainActivity:Activity() {
    private lateinit var repo:ModelRepository
    private lateinit var body:LinearLayout
    private lateinit var scroll:ScrollView
    private lateinit var navigation:LinearLayout
    private var page=0
    private var remote=false
    private val listener:()->Unit = { if(!isFinishing && !isDestroyed) render() }
    override fun onCreate(state:Bundle?) {
        super.onCreate(state); repo=ModelRepository.get(this)
        page=state?.getInt("page") ?: 0; remote=state?.getBoolean("remote") ?: false
        val root=Ui.column(this).apply { setBackgroundColor(Ui.paper) }
        val heading=Ui.row(this).apply { setPadding(d(24),d(17),d(24),d(15)) }
        val brand=Ui.column(this).apply { addView(Ui.text(this@MainActivity,"SCAN COMPANION",10f,Ui.teal,true)); addView(Ui.text(this@MainActivity,"扫描伴侣",24f,Ui.ink,true)) }
        heading.addView(brand,LinearLayout.LayoutParams(0,-2,1f))
        heading.addView(Ui.text(this,"v0.1 · Android",11f,Ui.muted))
        root.addView(heading)
        scroll=ScrollView(this).apply { isFillViewport=true; clipToPadding=false }
        body=Ui.column(this).apply { setPadding(d(20),0,d(20),d(24)) }
        scroll.addView(body); root.addView(scroll,LinearLayout.LayoutParams(-1,0,1f))
        navigation=Ui.row(this).apply { setPadding(d(14),d(9),d(14),d(9)); setBackgroundColor(Color.WHITE) }
        root.addView(navigation); setContentView(root); insets(root); render()
    }
    override fun onStart() { super.onStart(); repo.listeners.add(listener) }
    override fun onStop() { repo.listeners.remove(listener); super.onStop() }
    override fun onSaveInstanceState(out:Bundle) { out.putInt("page",page);out.putBoolean("remote",remote);super.onSaveInstanceState(out) }
    private fun d(value:Int)=Ui.dp(this,value)
    private fun add(view:View,top:Int=12) { body.addView(view,Ui.margin(this,top=top)) }
    private fun title(value:String,description:String) {
        add(Ui.text(this,value,24f,Ui.ink,true),8); add(Ui.text(this,description,13f,Ui.muted),4)
    }
    private fun render() {
        val oldY=scroll.scrollY; body.removeAllViews(); navigation.removeAllViews()
        listOf("◈  模型库","⌘  设备","⇅  传输").forEachIndexed { index,label ->
            navigation.addView(Ui.button(this,label,index==page) { page=index; scroll.scrollTo(0,0); render() },LinearLayout.LayoutParams(0,-2,1f).apply { marginStart=d(4);marginEnd=d(4) })
        }
        when(page) { 0->models();1->devicePage();else->transfers() }
        scroll.post { scroll.scrollTo(0,oldY) }
    }
    private fun models() {
        val hero=Ui.column(this).apply { background=Ui.background(Ui.ink,d(22)); setPadding(d(22),d(22),d(22),d(22)) }
        hero.addView(Ui.text(this,"从工作站，到你手中",11f,Ui.mint,true))
        hero.addView(Ui.text(this,"扫描，随手可见。",25f,Color.WHITE,true),Ui.margin(this,top=9))
        hero.addView(Ui.text(this,"接收 Jetson 点云与网格\n旋转检查，离线保存，分享模型。",13f,Color.rgb(180,202,208)),Ui.margin(this,top=9))
        val heroActions=Ui.row(this)
        heroActions.addView(Ui.button(this,if(repo.device==null)"连接 Jetson  →" else "查看工作站  →",true) { page=1;render() },LinearLayout.LayoutParams(0,-2,1f))
        heroActions.addView(Ui.button(this,"体验三维",false) { startActivity(Intent(this,ViewerActivity::class.java).putExtra("demo",true)) },LinearLayout.LayoutParams(0,-2,1f).apply { marginStart=d(10) })
        hero.addView(heroActions,Ui.margin(this,top=20)); add(hero,2)
        val controls=Ui.row(this)
        controls.addView(Ui.button(this,"本机模型",!remote) { remote=false;render() },LinearLayout.LayoutParams(0,-2,1f))
        controls.addView(Ui.button(this,"Jetson 结果",remote) { remote=true;render();repo.refresh() },LinearLayout.LayoutParams(0,-2,1f).apply { marginStart=d(8) })
        add(controls,22)
        val section=Ui.row(this)
        section.addView(Ui.text(this,if(remote)"已发布结果" else "离线模型库",18f,Ui.ink,true),LinearLayout.LayoutParams(0,-2,1f))
        section.addView(Ui.button(this,if(remote)"刷新" else "导入文件") { if(remote)repo.refresh() else importModel() })
        add(section,18)
        add(Ui.text(this,if(remote)repo.connectionStatus else "PLY 点云 · PLY / STL 网格 · 单位 mm",11f,Ui.muted),6)
        val items=if(remote)repo.remote else repo.library()
        if(items.isEmpty()) {
            val empty=card()
            empty.addView(Ui.text(this,if(remote)"等待工作站发布模型" else "让第一个模型来到这里",18f,Ui.ink,true))
            empty.addView(Ui.text(this,if(remote)"连接设备后，只显示服务已发布的完整结果。\n可先在“设备”页导入配对信息。" else "从 Jetson 下载，或从手机导入 PLY / STL。\n下载后，无网络也能继续查看。",13f,Ui.muted),Ui.margin(this,top=9))
            if(!remote)empty.addView(Ui.button(this,"打开演示点云") { startActivity(Intent(this,ViewerActivity::class.java).putExtra("demo",true)) },Ui.margin(this,top=16))
            add(empty)
        } else items.forEach { model -> add(modelCard(model),12) }
        add(Ui.text(this,"先查看，再交付。打印对接将在后续版本开放。",11f,Ui.muted),20)
    }
    private fun card()=Ui.column(this).apply { background=Ui.background(Color.WHITE,d(18));setPadding(d(18),d(18),d(18),d(18)) }
    private fun modelCard(model:JSONObject):View {
        val card=card(); val row=Ui.row(this)
        val key=model.optString("local_key",repo.modelKey(model))
        val thumbnail=File(File(repo.root,key),"thumbnail.png")
        val hasThumbnail=ModelRepository.safeKey(key) && thumbnail.isFile
        val glyph:View=if(hasThumbnail)ImageView(this).apply {setImageBitmap(android.graphics.BitmapFactory.decodeFile(thumbnail.path));scaleType=ImageView.ScaleType.CENTER_CROP} else ModelGlyph(this,model.optString("kind")=="mesh")
        row.addView(glyph,LinearLayout.LayoutParams(d(66),d(74)))
        val info=Ui.column(this).apply { setPadding(d(14),0,0,0) }
        info.addView(Ui.text(this,model.optString("local_name",model.optString("name","未命名模型")),16f,Ui.ink,true))
        val kind=if(model.optString("kind")=="mesh")"三角网格" else "点云"
        val vertices=model.optLong("vertices")
        info.addView(Ui.text(this,"$kind  ·  %,d 点".format(vertices),12f,Ui.muted),Ui.margin(this,top=4))
        val bounds=model.optJSONArray("bounds_mm")
        val dimensions=if(bounds!=null) (0..2).joinToString(" × ") { "%.1f".format(bounds.getJSONArray(1).getDouble(it)-bounds.getJSONArray(0).getDouble(it)) }+" mm" else ""
        info.addView(Ui.text(this,dimensions,11f,Ui.teal),Ui.margin(this,top=3))
        row.addView(info,LinearLayout.LayoutParams(0,-2,1f)); card.addView(row)
        val original=repo.file(model,"original"); val preview=repo.file(model,"preview")
        card.addView(Ui.text(this,(if(original!=null)"● 原件已保存" else if(preview!=null)"● 轻量预览已保存" else "○ 尚未下载")+(if(hasThumbnail)"  ·  本地模型缩略图" else "  ·  左图为类型示意"),10f,Ui.muted),Ui.margin(this,top=10))
        val actions=Ui.row(this)
        actions.addView(Ui.button(this,"查看模型",true) { open(model) },LinearLayout.LayoutParams(0,-2,1f))
        actions.addView(Ui.button(this,if(remote && original==null)"下载原件" else "更多") {
            if(remote && original==null)download(model,"original",false) else options(model)
        },LinearLayout.LayoutParams(0,-2,1f).apply { marginStart=d(8) })
        card.addView(actions,Ui.margin(this,top=12))
        return card
    }
    private fun open(model:JSONObject) {
        val mesh=model.optString("kind")=="mesh"
        val file=if(mesh)repo.file(model,"original") ?: repo.file(model,"preview") else repo.file(model,"preview") ?: repo.file(model,"original")
        if(file!=null)showViewer(model,file) else if(remote)download(model,if(mesh)"original" else "preview",true) else toast("模型文件已丢失，请重新下载或导入")
    }
    private fun showViewer(model:JSONObject,file:File) {
        if(isFinishing || isDestroyed)return
        val key=model.optString("local_key",repo.modelKey(model))
        startActivity(Intent(this,ViewerActivity::class.java).putExtra("key",key).putExtra("filename",file.name))
    }
    private fun download(model:JSONObject,role:String,open:Boolean) {
        repo.download(model,role) { file,error ->
            if(error!=null)toast(error) else if(file!=null) { if(open)showViewer(model,file) else toast("原件已保存，可离线查看或分享") }
        }
        toast(if(role=="preview")"正在下载轻量预览…" else "正在保存原件，可在传输页暂停")
    }
    private fun options(model:JSONObject) {
        val file=repo.file(model,"original")
        val choices=mutableListOf<String>()
        if(file!=null)choices.add("分享原件")
        if(model.has("local_key")) { choices.add("名称与备注"); choices.add("删除本机副本") }
        choices.add("模型信息")
        AlertDialog.Builder(this).setTitle(model.optString("local_name",model.optString("name"))).setItems(choices.toTypedArray()) { _,index ->
            when(choices[index]) {
                "分享原件" -> file?.let { ModelFileProvider.share(this,it,model.optString("local_key",repo.modelKey(model))) }
                "名称与备注" -> edit(model)
                "删除本机副本" -> AlertDialog.Builder(this).setTitle("删除本机副本？").setMessage("Jetson 原件不受影响，之后可重新下载。")
                    .setNegativeButton("取消",null).setPositiveButton("删除") { _,_ -> try { repo.delete(model) } catch(e:Exception){toast(e.message ?: "删除失败")} }.show()
                else -> AlertDialog.Builder(this).setTitle("模型信息").setMessage("来源：${model.optString("device_name",repo.device?.name ?: "Jetson")}\n类型：${model.optString("result_type","本地导入")}\n单位：mm\n点数：${model.optLong("vertices")}\n面数：${model.optLong("faces")}\n时间：${model.optString("created")}\n备注：${model.optString("note","无")}\n\n预览抽样仅影响显示，原件保留完整数据。")
                    .setPositiveButton("知道了",null).show()
            }
        }.show()
    }
    private fun edit(model:JSONObject) {
        val column=Ui.column(this).apply {setPadding(d(22),d(8),d(22),0)}
        val name=EditText(this).apply {setText(model.optString("local_name",model.optString("name")));hint="模型名称";setSingleLine()}
        val note=EditText(this).apply {setText(model.optString("note"));hint="备注";minLines=2}
        column.addView(name);column.addView(note)
        AlertDialog.Builder(this).setTitle("名称与备注").setView(column).setNegativeButton("取消",null).setPositiveButton("保存") {_,_->
            try { repo.edit(model,name.text.toString().ifBlank { model.optString("name") },note.text.toString()) }catch(e:Exception){toast(e.message ?: "保存失败")}
        }.show()
    }
    private fun devicePage() {
        title("连接工作站","与 Jetson 位于同一 Wi-Fi 或局域网，安全接收模型。")
        val card=card(); val device=repo.device
        card.addView(Ui.text(this,device?.name ?: "还没有连接 Jetson",20f,Ui.ink,true))
        card.addView(Ui.text(this,device?.address ?: "使用配对文件、二维码或手动填写建立连接。",13f,Ui.muted),Ui.margin(this,top=8))
        card.addView(Ui.text(this,repo.connectionStatus,12f,Ui.teal),Ui.margin(this,top=8))
        if(device!=null) {
            card.addView(Ui.button(this,"刷新设备结果",true) {repo.refresh()},Ui.margin(this,top=18))
            card.addView(Ui.button(this,"忘记此设备") { AlertDialog.Builder(this).setTitle("忘记设备？").setMessage("已下载模型仍保留，未完成下载会暂停。")
                .setNegativeButton("取消",null).setPositiveButton("忘记") {_,_->repo.unpair()}.show() },Ui.margin(this,top=8))
        }
        add(card,20)
        add(Ui.button(this,"导入 .scanpair 配对文件",true) {startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE),100)},18)
        add(Ui.button(this,"扫描本地生成的配对二维码") {startActivityForResult(Intent(this,QrScannerActivity::class.java),102)},10)
        add(Ui.button(this,"粘贴配对信息 / 手动填写") {pairingDialog()},10)
        val guide=card()
        guide.addView(Ui.text(this,"如何获取配对信息",16f,Ui.ink,true))
        guide.addView(Ui.text(this,"1  在 Jetson 初始化并启动模型服务\n2  生成指向局域网地址的 device.scanpair\n3  将文件传到手机，或扫描本地二维码\n4  在手机确认设备后获取已发布结果",13f,Ui.muted),Ui.margin(this,top=10))
        guide.addView(Ui.text(this,"配对文件含访问密钥，请仅通过可信方式传递。App 不需要相机原图或 Jetson SSH 密码。",11f,Ui.muted),Ui.margin(this,top=12));add(guide,22)
    }
    private fun pairingDialog() {
        val input=EditText(this).apply {hint="粘贴 device.scanpair 的 JSON 内容";minLines=5;maxLines=10;setTextIsSelectable(true);textSize=12f;inputType=InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE}
        AlertDialog.Builder(this).setTitle("粘贴配对信息").setView(input).setNegativeButton("取消",null).setNeutralButton("手动填写") {_,_->manualPair()}
            .setPositiveButton("核对并连接") {_,_->confirmPair(input.text.toString())}.show()
    }
    private fun manualPair() {
        val fields=Ui.column(this).apply{setPadding(d(20),0,d(20),0)}
        val inputs=listOf("HTTPS 地址（含端口）","设备编号 device_id","证书 SHA256 指纹","访问密钥 token").map { hint -> EditText(this).apply {this.hint=hint;textSize=12f;setSingleLine();fields.addView(this)} }
        inputs.last().inputType=InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
        AlertDialog.Builder(this).setTitle("手动配对 Jetson").setView(fields).setNegativeButton("取消",null).setPositiveButton("核对并连接") {_,_->
            confirmPair(JSONObject().put("version",1).put("address",inputs[0].text.toString().trim()).put("device_id",inputs[1].text.toString().trim())
                .put("fingerprint",inputs[2].text.toString().trim()).put("token",inputs[3].text.toString().trim()).toString())
        }.show()
    }
    private fun confirmPair(value:String) {
        try {
            val device=Device.parse(value)
            AlertDialog.Builder(this).setTitle("连接此工作站？").setMessage("${device.name}\n${device.address}\n\n证书指纹\n${device.fingerprint.chunked(8).joinToString(" ")}\n\n请确认信息来自你的 Jetson。")
                .setNegativeButton("取消",null).setPositiveButton("确认连接") {_,_->
                    toast("正在验证设备…");repo.pair(device) { error -> toast(error ?: "连接成功");if(error==null){page=0;remote=true;render()} }
                }.show()
        }catch(e:Exception){toast(e.message ?: "配对信息无效")}
    }
    private fun transfers() {
        title("传输任务","按版本校验文件；暂停或断线后可重新选择下载继续。")
        if(repo.transfers.isEmpty()) {val empty=card();empty.addView(Ui.text(this,"暂时没有传输任务",18f,Ui.ink,true));empty.addView(Ui.text(this,"在 Jetson 结果中选择查看预览或下载原件。",13f,Ui.muted),Ui.margin(this));add(empty,22)}
        repo.transfers.toList().reversed().forEach {task->
            val card=card();card.addView(Ui.text(this,task.name,16f,Ui.ink,true));card.addView(Ui.text(this,if(task.role=="preview")"轻量预览" else "完整原件",11f,Ui.muted),Ui.margin(this,top=4))
            val progress=ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal).apply{max=1000;progress=if(task.total>0)(task.done*1000/task.total).toInt() else 0}
            card.addView(progress,Ui.margin(this,top=12));card.addView(Ui.text(this,"${task.status}\n${Ui.bytes(task.done)} / ${Ui.bytes(task.total)}",12f,Ui.muted),Ui.margin(this,top=6))
            if(task.active)card.addView(Ui.button(this,"暂停下载") {task.cancelled=true;task.status="正在暂停…";repo.notifyChange()},Ui.margin(this,top=10))
            add(card,14)
        }
        add(Ui.text(this,"下载期间请保持 App 打开。若系统回收进程，返回模型列表重新下载可续传已有分片。",11f,Ui.muted),20)
    }
    private fun importModel() {startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE),101)}
    @Deprecated("Platform callback retained for dependency-free Activity")
    override fun onActivityResult(request:Int,result:Int,data:Intent?) {
        super.onActivityResult(request,result,data)
        if(result!=RESULT_OK)return
        if(request==102){data?.getStringExtra("pairing")?.let{confirmPair(it)};return}
        val uri=data?.data ?: return
        try {
            if(request==100) {
                val text=contentResolver.openInputStream(uri)?.use { input ->
                    val output=java.io.ByteArrayOutputStream();val bytes=ByteArray(1024)
                    while(true){val n=input.read(bytes);if(n<0)break;output.write(bytes,0,n);require(output.size()<=8192){"配对文件过大"}}
                    output.toString("UTF-8")
                } ?: throw IllegalArgumentException("文件无法读取")
                confirmPair(text)
            } else if(request==101) {
                var name=uri.lastPathSegment ?: "model.ply"
                contentResolver.query(uri,arrayOf(OpenableColumns.DISPLAY_NAME),null,null,null)?.use {cursor->if(cursor.moveToFirst())name=cursor.getString(0)}
                val extension=name.substringAfterLast('.').lowercase()
                require(extension in listOf("ply","stl")){"请选择 .ply 或 .stl 文件"}
                val input=contentResolver.openInputStream(uri) ?: throw IllegalArgumentException("文件无法读取")
                toast("正在导入和检查模型…");repo.importFile(input,extension,name) {error->toast(error ?: "导入完成");remote=false;render()}
            }
        }catch(e:Exception){toast(e.message ?: "文件读取失败")}
    }
    private fun toast(message:String){if(!isDestroyed)Toast.makeText(this,message,Toast.LENGTH_LONG).show()}
}
