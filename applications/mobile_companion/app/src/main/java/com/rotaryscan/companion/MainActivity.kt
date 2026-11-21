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
    private var pairingStep=0
    private var otherMethodsExpanded=false
    private val listener:()->Unit = { if(!isFinishing && !isDestroyed) render() }
    override fun onCreate(state:Bundle?) {
        super.onCreate(state); repo=ModelRepository.get(this)
        page=state?.getInt("page") ?: 0; remote=state?.getBoolean("remote") ?: false
        if(state==null && intent.getBooleanExtra("open_connection",false))page=1
        pairingStep=state?.getInt("pairing_step") ?: 0
        otherMethodsExpanded=state?.getBoolean("other_methods") ?: false
        val root=Ui.column(this).apply { setBackgroundColor(Ui.paper) }
        val heading=Ui.row(this).apply { setPadding(d(24),d(17),d(24),d(15)) }
        val brand=Ui.column(this).apply { addView(Ui.text(this@MainActivity,"3D Scanner mobile",20f,Ui.ink,true)) }
        heading.addView(brand,LinearLayout.LayoutParams(0,-2,1f))
        heading.addView(Ui.link(this,"帮助") {showHelp()}.apply{tag="home_help"})
        root.addView(heading)
        scroll=ScrollView(this).apply { isFillViewport=true; clipToPadding=false }
        body=Ui.column(this).apply { setPadding(d(20),0,d(20),d(24)) }
        scroll.addView(body); root.addView(scroll,LinearLayout.LayoutParams(-1,0,1f))
        navigation=Ui.row(this).apply { setPadding(d(10),d(9),d(10),d(9)); setBackgroundColor(Color.WHITE) }
        root.addView(navigation); setContentView(root); insets(root); render()
    }
    override fun onStart() { super.onStart(); repo.listeners.add(listener); render() }
    override fun onStop() { repo.listeners.remove(listener); super.onStop() }
    override fun onSaveInstanceState(out:Bundle) {
        out.putInt("page",page);out.putBoolean("remote",remote);out.putInt("pairing_step",pairingStep)
        out.putBoolean("other_methods",otherMethodsExpanded);super.onSaveInstanceState(out)
    }
    private fun d(value:Int)=Ui.dp(this,value)
    private fun add(view:View,top:Int=12) { body.addView(view,Ui.margin(this,top=top)) }
    private fun title(value:String,description:String) {
        add(Ui.text(this,value,24f,Ui.ink,true),8); add(Ui.text(this,description,13f,Ui.muted),4)
    }
    private fun render() {
        val oldY=scroll.scrollY; body.removeAllViews(); navigation.removeAllViews()
        val tabs=listOf(Triple("我的模型",0,"nav_0"),Triple("✦ AI 助手",3,"nav_3"),Triple("连接扫描仪",1,"nav_1"),Triple("传输",2,"nav_2"))
        tabs.forEach { (label,target,tagId) ->
            val selected=target==page
            val tab=Ui.button(this,label,selected) {
                if(target==3) openAiAssistant() else navigate(target)
            }.apply {
                tag=tagId; textSize=12f; maxLines=1; ellipsize=android.text.TextUtils.TruncateAt.END
                setPadding(d(6),d(11),d(6),d(11))
                if(target==3) {
                    setTextColor(Ui.ink)
                    background=Ui.background(Color.rgb(214,244,233),d(12))
                }
            }
            navigation.addView(tab,LinearLayout.LayoutParams(0,-2,1f).apply { marginStart=d(3);marginEnd=d(3) })
        }
        when(page) { 0->models();1->devicePage();else->transfers() }
        scroll.post { scroll.scrollTo(0,oldY) }
    }
    private fun navigate(target:Int,scanResults:Boolean?=null) {
        page=target;if(scanResults!=null)remote=scanResults;scroll.scrollTo(0,0);render()
    }
    private fun scannerResults() {navigate(0,true);repo.refresh()}
    private fun scannerActionLabel():String=when(repo.connectionState) {
        ConnectionState.CONNECTED->"查看扫描结果"
        ConnectionState.CONNECTING->"正在连接…"
        else->"连接扫描仪"
    }
    private fun connectOrShowResults() {
        when {
            repo.device==null->navigate(1)
            repo.connectionState==ConnectionState.CONNECTED->scannerResults()
            repo.connectionState!=ConnectionState.CONNECTING->repo.refresh()
        }
    }
    private fun models() {
        val local=repo.library()
        title("我的模型","本地已保存 ${local.size} 个模型")
        if(repo.device!=null) {
            val connection=Ui.row(this).apply{background=Ui.background(Color.WHITE,d(14));setPadding(d(14),d(10),d(14),d(10))}
            connection.addView(Ui.text(this,connectionLabel(),12f,Ui.teal),LinearLayout.LayoutParams(0,-2,1f))
            connection.addView(Ui.link(this,if(repo.connectionState==ConnectionState.CONNECTED)"查看已接收模型 →" else "连接 →") {connectOrShowResults()}.apply {
                isEnabled=repo.connectionState!=ConnectionState.CONNECTING
                alpha=if(isEnabled)1f else .5f
            })
            add(connection,18)
            val aiHero=Ui.row(this).apply {
                tag="ai_assistant_entry"
                background=Ui.background(Color.rgb(19,45,53),d(18))
                setPadding(d(18),d(16),d(16),d(16))
                isClickable=true; isFocusable=true
                setOnClickListener { openAiAssistant() }
                val heroText=Ui.column(this@MainActivity).apply {
                    addView(Ui.text(this@MainActivity,"✦ AI 模型助手",17f,Color.WHITE,true))
                    addView(Ui.text(this@MainActivity,"询问模型尺寸、封闭性与主机状态",12f,Color.rgb(180,215,206)),Ui.margin(this@MainActivity,top=4))
                }
                addView(heroText,LinearLayout.LayoutParams(0,-2,1f))
                val cta=Ui.button(this@MainActivity,"开始对话",true) { openAiAssistant() }.apply {
                    textSize=13f; setPadding(d(14),d(9),d(14),d(9))
                }
                addView(cta,LinearLayout.LayoutParams(-2,-2).apply { marginStart=d(10) })
            }
            add(aiHero,12)
            add(Ui.link(this,"查看重建进度 →"){openHostProgress()}.apply{tag="host_progress_entry"},2)
            val controls=Ui.row(this)
            controls.addView(Ui.button(this,"本地模型",!remote) {remote=false;render()},LinearLayout.LayoutParams(0,-2,1f))
            controls.addView(Ui.button(this,"已接收模型",remote) {scannerResults()},LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(8)})
            add(controls,16)
        } else remote=false
        if(remote && repo.connectionState==ConnectionState.ERROR) {
            val problem=card()
            problem.addView(Ui.text(this,"暂时连不上扫描仪",16f,Ui.ink,true))
            problem.addView(Ui.text(this,repo.connectionStatus,12f,Ui.muted),Ui.margin(this,top=6))
            problem.addView(Ui.button(this,"重新连接",true){repo.refresh()},Ui.margin(this,top=12))
            problem.addView(Ui.link(this,"检查连接方法"){connectionHelp()});add(problem,14)
        }
        val items=if(remote)repo.remote else local
        if(items.isEmpty()) {
            val empty=card()
            empty.addView(ModelGlyph(this,false),LinearLayout.LayoutParams(-1,d(140)))
            val waiting=remote && repo.connectionState==ConnectionState.CONNECTING
            val label=when{waiting->"正在获取模型…";remote->"扫描仪还未发布模型";repo.device==null->"连接扫描仪，接收你的模型";else->"这里还没有保存的模型"}
            empty.addView(Ui.text(this,label,19f,Ui.ink,true),Ui.margin(this,top=18))
            val description=when{waiting->"连接成功后，结果会显示在这里。";remote->"在扫描仪上发布完成的模型，再刷新即可。";repo.device==null->"同一 Wi-Fi 下扫码连接，选择模型即可查看。";else->"从扫描仪接收，或导入手机上的模型文件。"}
            empty.addView(Ui.text(this,description,13f,Ui.muted),Ui.margin(this,top=8))
            if(!waiting)empty.addView(Ui.button(this,if(remote)"刷新结果" else scannerActionLabel(),true) {
                if(remote)repo.refresh() else connectOrShowResults()
            }.apply{tag="home_primary";isEnabled=repo.connectionState!=ConnectionState.CONNECTING;alpha=if(isEnabled)1f else .5f},Ui.margin(this,top=20))
            if(remote)empty.addView(Ui.link(this,"为什么没有模型？"){publishHelp()})
            add(empty,22)
            if(!remote) {
                add(Ui.link(this,"导入已有模型"){importModel()}.apply{tag="import_model"},6)
                add(Ui.link(this,"先试试演示"){startActivity(Intent(this,ViewerActivity::class.java).putExtra("demo",true))}.apply{tag="demo_model"},0)
            }
        } else {
            val section=Ui.row(this)
            section.addView(Ui.text(this,"${items.size} 个模型",13f,Ui.muted),LinearLayout.LayoutParams(0,-2,1f))
            section.addView(Ui.link(this,if(remote)"刷新" else "导入") {if(remote)repo.refresh() else importModel()}.apply{tag="import_model"})
            add(section,12)
            items.forEach {model->add(modelCard(model),12)}
        }
    }
    private fun connectionLabel():String=when(repo.connectionState) {
        ConnectionState.CONNECTED->"● 扫描仪已连接"
        ConnectionState.CONNECTING->"◌ 正在连接扫描仪…"
        ConnectionState.ERROR->"○ 扫描仪连接已断开"
        else->"○ 扫描仪已保存，点击连接"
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
        info.addView(Ui.text(this,kind,12f,Ui.muted),Ui.margin(this,top=4))
        val bounds=model.optJSONArray("bounds_mm")
        val dimensions=if(bounds!=null) (0..2).joinToString(" × ") { "%.1f".format(bounds.getJSONArray(1).getDouble(it)-bounds.getJSONArray(0).getDouble(it)) }+" mm" else ""
        info.addView(Ui.text(this,dimensions,11f,Ui.teal),Ui.margin(this,top=3))
        row.addView(info,LinearLayout.LayoutParams(0,-2,1f))
        row.addView(Ui.link(this,"更多"){options(model)});card.addView(row)
        val original=repo.file(model,"original"); val preview=repo.file(model,"preview")
        card.addView(Ui.text(this,if(original!=null)"可离线查看 · 完整模型已保存" else if(preview!=null)"可离线查看 · 已保存快速预览" else "点击查看时接收模型 · 缩略图待生成",11f,Ui.muted),Ui.margin(this,top=10))
        if(canAskAiFor(model)) {
            val actions=Ui.row(this)
            actions.addView(Ui.button(this,"查看模型",true) {open(model)},LinearLayout.LayoutParams(0,-2,1.35f))
            actions.addView(Ui.button(this,"✦ 问 AI",false) {openAiAssistant(model)}.apply {
                tag="model_card_ai"; setTextColor(Ui.ink); background=Ui.background(Color.rgb(214,244,233),d(12))
            },LinearLayout.LayoutParams(0,-2,0.85f).apply{marginStart=d(8)})
            card.addView(actions,Ui.margin(this,top=12))
        } else {
            card.addView(Ui.button(this,"查看模型",true) {open(model)},Ui.margin(this,top=12))
        }
        if(remote && original==null)card.addView(Ui.link(this,"保存完整模型"){download(model,"original",false)})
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
        if(repo.device==null){navigate(1);return}
        repo.download(model,role) receive@{ file,error ->
            if(isFinishing || isDestroyed)return@receive
            if(error!=null)AlertDialog.Builder(this).setTitle("模型还没接收完成").setMessage("$error\n\n已接收的部分会保留，可以稍后继续。")
                .setNegativeButton("稍后再试",null).setNeutralButton("检查连接"){_,_->navigate(1)}
                .setPositiveButton("重试"){_,_->download(model,role,open)}.show()
            else if(file!=null) {if(open)showViewer(model,file) else toast("完整模型已保存，离线也能看")}
        }
        toast(if(role=="preview")"正在接收快速预览，可在传输页查看" else "正在接收完整模型，可在传输页查看")
    }
    private fun options(model:JSONObject) {
        val file=repo.file(model,"original")
        val choices=mutableListOf<String>()
        val canAskAi=canAskAiFor(model)
        if(canAskAi)choices.add("问 AI 模型参数")
        if(file!=null)choices.add("分享原件")
        if(model.has("local_key")) { choices.add("名称与备注"); choices.add("删除本机副本") }
        choices.add("模型信息")
        AlertDialog.Builder(this).setTitle(model.optString("local_name",model.optString("name"))).setItems(choices.toTypedArray()) { _,index ->
            when(choices[index]) {
                "问 AI 模型参数" -> openAiAssistant(model)
                "分享原件" -> file?.let { ModelFileProvider.share(this,it,model.optString("local_key",repo.modelKey(model))) }
                "名称与备注" -> edit(model)
                "删除本机副本" -> AlertDialog.Builder(this).setTitle("删除手机上的模型？").setMessage("扫描仪上的原件仍然保留，之后可以重新接收。")
                    .setNegativeButton("取消",null).setPositiveButton("删除") { _,_ -> try { repo.delete(model) } catch(e:Exception){toast(e.message ?: "删除失败")} }.show()
                else -> AlertDialog.Builder(this).setTitle("模型信息").setMessage("来源：${model.optString("device_name",repo.device?.name ?: "Jetson")}\n类型：${model.optString("result_type","本地导入")}\n单位：mm\n点数：${model.optLong("vertices")}\n面数：${model.optLong("faces")}\n时间：${model.optString("created")}\n备注：${model.optString("note","无")}\n\n预览抽样仅影响显示，原件保留完整数据。")
                    .setPositiveButton("知道了",null).show()
            }
        }.show()
    }
    private fun canAskAiFor(model:JSONObject):Boolean {
        val device=repo.device ?: return false
        val id=model.optString("id")
        if(!id.matches(Regex("[a-f0-9]{24}")))return false
        if(model in repo.remote || (remote && !model.has("local_key")))return !model.has("device_id") || model.optString("device_id")==device.id
        return model.optString("device_id")==device.id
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
    private fun openHostProgress() {
        if(repo.device==null || repo.connectionState!=ConnectionState.CONNECTED) {
            navigate(1);toast("请先连接设备，再查看这台设备的重建进度");return
        }
        startActivity(Intent(this,HostProgressActivity::class.java))
    }
    private fun openAiAssistant(model:JSONObject?=null) {
        val intent=Intent(this,AiAssistantActivity::class.java)
        if(model!=null && canAskAiFor(model)) {
            intent.putExtra("model_id",model.optString("id"))
            intent.putExtra("model_name",model.optString("local_name",model.optString("name")))
        }
        startActivity(intent)
    }
    private fun devicePage() {
        title("连接扫描仪",if(repo.device==null)"只需连接一次，之后打开即可接收模型" else "已保存一台扫描仪，可直接连接")
        val device=repo.device
        if(device!=null) {
            val deviceCard=card()
            deviceCard.addView(Ui.text(this,device.name,20f,Ui.ink,true))
            deviceCard.addView(Ui.text(this,connectionLabel(),12f,Ui.teal),Ui.margin(this,top=8))
            if(repo.connectionState==ConnectionState.ERROR)deviceCard.addView(Ui.text(this,repo.connectionStatus,12f,Ui.muted),Ui.margin(this,top=8))
            val returning=intent.getBooleanExtra("return_after_connection",false)
            val action=if(returning && repo.connectionState!=ConnectionState.CONNECTING)"连接并继续" else scannerActionLabel()
            deviceCard.addView(Ui.button(this,action,true){if(returning)connectDevice(device)else connectOrShowResults()}.apply {
                tag="saved_connection_action";isEnabled=repo.connectionState!=ConnectionState.CONNECTING;alpha=if(isEnabled)1f else .5f
            },Ui.margin(this,top=20))
            deviceCard.addView(Ui.button(this,"查看重建进度",false){openHostProgress()}.apply{tag="device_host_progress_entry"},Ui.margin(this,top=10))
            deviceCard.addView(Ui.button(this,"✦ AI 模型助手",false){openAiAssistant()}.apply {
                tag="device_ai_assistant_entry"; setTextColor(Ui.ink); background=Ui.background(Color.rgb(214,244,233),d(12))
            },Ui.margin(this,top=10))
            deviceCard.addView(Ui.link(this,"连接详情"){
                AlertDialog.Builder(this).setTitle("扫描仪详情").setMessage("${device.name}\n${device.address}\n\n身份指纹\n${device.fingerprint.chunked(8).joinToString(" ")}")
                    .setNegativeButton("关闭",null).setPositiveButton("忘记连接"){_,_->confirmUnpair()}.show()
            })
            add(deviceCard,22)
            add(Ui.link(this,"连接遇到问题？"){connectionHelp()})
            add(Ui.link(this,"连接另一台扫描仪"){confirmUnpair()},0)
            return
        }
        val steps=Ui.row(this)
        listOf("1  同一 Wi-Fi","2  打开连接码","3  手机扫码").forEachIndexed {index,text->
            steps.addView(Ui.text(this,text,11f,if(index==pairingStep)Ui.teal else Ui.muted,index==pairingStep),LinearLayout.LayoutParams(0,-2,1f))
        }
        add(steps,24)
        val guide=card()
        val heading=listOf("先连同一个 Wi-Fi","在扫描仪上打开连接码","扫码，开始连接")
        val summary=listOf("手机和扫描仪需要处于同一个网络。","点击扫描仪窗口右上角的“连接手机”。","将连接码放入取景画面，确认扫描仪后即可。")
        guide.addView(ConnectionIllustration(this,pairingStep),LinearLayout.LayoutParams(-1,d(142)))
        guide.addView(Ui.text(this,heading[pairingStep],20f,Ui.ink,true).apply{tag="pair_step_title"},Ui.margin(this,top=18))
        guide.addView(Ui.text(this,summary[pairingStep],13f,Ui.muted),Ui.margin(this,top=8))
        val primary=listOf("已连接同一 Wi-Fi，下一步","连接码已打开，下一步","扫码连接")
        guide.addView(Ui.button(this,primary[pairingStep],true){
            if(pairingStep<2){pairingStep++;render()}else startActivityForResult(Intent(this,QrScannerActivity::class.java),102)
        }.apply{tag=if(pairingStep==2)"pair_scan" else "pair_next"},Ui.margin(this,top=22))
        if(pairingStep>0)guide.addView(Ui.link(this,"上一步"){pairingStep--;render()}.apply{tag="pair_previous"})
        add(guide,18)
        add(Ui.link(this,if(pairingStep==0)"不确定怎么连接？" else "找不到连接码？"){connectionHelp()}.apply{tag="connection_help"},8)
        add(Ui.link(this,if(otherMethodsExpanded)"收起其他连接方式 ↑" else "其他连接方式 ↓"){otherMethodsExpanded=!otherMethodsExpanded;render()}.apply{tag="other_methods"},0)
        if(otherMethodsExpanded) {
            val alternate=card()
            alternate.addView(Ui.button(this,"导入连接文件"){startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE),100)}.apply{tag="pair_file"})
            alternate.addView(Ui.link(this,"粘贴连接信息"){pairingDialog()})
            alternate.addView(Ui.link(this,"手动填写（高级）"){manualPair()})
            add(alternate,2)
        }
    }
    private fun confirmUnpair() {
        AlertDialog.Builder(this).setTitle("重新选择扫描仪？").setMessage("已保存的模型仍可离线查看，正在接收的任务会暂停。")
            .setNegativeButton("取消",null).setPositiveButton("继续"){_,_->pairingStep=0;repo.unpair()}.show()
    }
    private fun connectionHelp() {
        val guide=Ui.column(this).apply{setPadding(d(22),d(8),d(22),d(8))}
        guide.addView(Ui.step(this,1,"确认网络","手机打开 Wi-Fi，选择与扫描仪相同的网络；避免使用隔离的访客网络。"))
        guide.addView(Ui.step(this,2,"打开扫描仪连接码","在扫描仪窗口右上角点击“连接手机”，保持连接码窗口打开。"),Ui.margin(this,top=18))
        guide.addView(Ui.step(this,3,"回手机扫码","允许相机权限，扫描连接码，再点击“连接并查看模型”。"),Ui.margin(this,top=18))
        guide.addView(Ui.text(this,"扫描仪还没有这个入口？可请操作者提供连接文件，在“其他连接方式”中导入。扫码只建立连接，不会开始扫描。",12f,Ui.muted),Ui.margin(this,top=18))
        AlertDialog.Builder(this).setTitle("连接帮助").setView(ScrollView(this).apply{addView(guide)}).setPositiveButton("知道了",null).show()
    }
    private fun publishHelp() {
        AlertDialog.Builder(this).setTitle("模型什么时候会出现？")
            .setMessage("扫描完成后，需要在扫描仪端发布该模型。\n\n在“连接手机”窗口选择“发布模型”，确认文件已生成完成，再回手机刷新。只有已发布的结果才会显示在这里。")
            .setPositiveButton("知道了",null).show()
    }
    private fun showHelp() {
        AlertDialog.Builder(this).setTitle("想了解什么？").setItems(arrayOf("第一次连接扫描仪","怎样接收与保存模型","旋转、缩放和分享模型","重新体验演示")){_,which->
            when(which){
                0->connectionHelp()
                1->AlertDialog.Builder(this).setTitle("接收模型").setMessage("连接扫描仪 → 打开“扫描仪上的模型” → 点击“查看模型”。\n\n点云先接收快速预览；需要离线保留原件时，选择“保存完整模型”。\n\n接收进度、暂停和重试都在“传输”页。接收时请保持 App 打开。").setPositiveButton("知道了",null).show()
                2->AlertDialog.Builder(this).setTitle("查看模型").setMessage("单指拖动旋转；双指合拢或张开缩放，双指一起拖动平移。\n\n“复位”恢复视角；“显示”调整颜色、坐标轴或网格线框；“更多”中可截图和分享。").setPositiveButton("知道了",null).show()
                else->startActivity(Intent(this,ViewerActivity::class.java).putExtra("demo",true))
            }
        }.show()
    }
    private fun pairingDialog() {
        val input=EditText(this).apply {hint="粘贴 device.scanpair 的 JSON 内容";minLines=5;maxLines=10;setTextIsSelectable(true);textSize=12f;inputType=InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE}
        AlertDialog.Builder(this).setTitle("粘贴连接信息").setView(input).setNegativeButton("取消",null).setNeutralButton("手动填写") {_,_->manualPair()}
            .setPositiveButton("核对并连接") {_,_->confirmPair(input.text.toString())}.show()
    }
    private fun manualPair() {
        val fields=Ui.column(this).apply{setPadding(d(20),0,d(20),0)}
        val inputs=listOf("HTTPS 地址（含端口）","设备编号 device_id","证书 SHA256 指纹","访问密钥 token").map { hint -> EditText(this).apply {this.hint=hint;textSize=12f;setSingleLine();fields.addView(this)} }
        inputs.last().inputType=InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
        AlertDialog.Builder(this).setTitle("手动连接扫描仪").setView(fields).setNegativeButton("取消",null).setPositiveButton("核对并连接") {_,_->
            confirmPair(JSONObject().put("version",1).put("address",inputs[0].text.toString().trim()).put("device_id",inputs[1].text.toString().trim())
                .put("fingerprint",inputs[2].text.toString().trim()).put("token",inputs[3].text.toString().trim()).toString())
        }.show()
    }
    private fun confirmPair(value:String) {
        try {
            val device=Device.parse(value)
            val content=Ui.column(this).apply{setPadding(d(24),d(8),d(24),0)}
            content.addView(Ui.text(this,device.name,18f,Ui.ink,true))
            content.addView(Ui.text(this,device.address,12f,Ui.muted),Ui.margin(this,top=4))
            content.addView(Ui.text(this,"确认这是你正在使用的扫描仪。",13f,Ui.muted),Ui.margin(this,top=14))
            content.addView(Ui.link(this,"查看身份指纹"){
                AlertDialog.Builder(this).setTitle("扫描仪身份").setMessage(device.fingerprint.chunked(8).joinToString(" ")).setPositiveButton("关闭",null).show()
            })
            AlertDialog.Builder(this).setTitle("找到扫描仪").setView(content)
                .setNegativeButton("取消",null).setPositiveButton("连接并查看模型") {_,_->connectDevice(device)}.show()
        }catch(_:Exception){toast("连接信息无效，请重新打开扫描仪的连接码，或导入新的连接文件")}
    }
    private fun connectDevice(device:Device) {
        toast("正在连接扫描仪…")
        repo.pair(device){error->
            if(isFinishing || isDestroyed)return@pair
            if(error==null){
                if(intent.getBooleanExtra("return_after_connection",false)){setResult(RESULT_OK);finish()}else navigate(0,true)
            }
            else AlertDialog.Builder(this).setTitle("还没连接成功").setMessage("$error\n\n确认手机和扫描仪在同一 Wi-Fi，并保持扫描仪的连接窗口打开。")
                .setNegativeButton("稍后再试",null).setNeutralButton("查看方法"){_,_->connectionHelp()}
                .setPositiveButton("重新尝试"){_,_->connectDevice(device)}.show()
        }
    }
    private fun transfers() {
        title("传输","查看模型接收进度")
        if(repo.transfers.isEmpty()) {
            val empty=card();empty.addView(Ui.text(this,"暂时没有接收任务",18f,Ui.ink,true))
            empty.addView(Ui.text(this,"在扫描仪结果中选择一个模型即可开始。",13f,Ui.muted),Ui.margin(this,top=8))
            empty.addView(Ui.button(this,scannerActionLabel(),true){connectOrShowResults()}.apply {
                isEnabled=repo.connectionState!=ConnectionState.CONNECTING;alpha=if(isEnabled)1f else .5f
            },Ui.margin(this,top=18));add(empty,22)
        }
        repo.transfers.toList().reversed().forEach {task->
            val card=card();card.addView(Ui.text(this,task.name,16f,Ui.ink,true));card.addView(Ui.text(this,if(task.role=="preview")"快速预览" else "完整模型",11f,Ui.muted),Ui.margin(this,top=4))
            val progress=ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal).apply{max=1000;progress=if(task.total>0)(task.done*1000/task.total).toInt() else 0}
            card.addView(progress,Ui.margin(this,top=12));card.addView(Ui.text(this,"${task.status}\n${Ui.bytes(task.done)} / ${Ui.bytes(task.total)}",12f,Ui.muted),Ui.margin(this,top=6))
            if(task.active)card.addView(Ui.button(this,"暂停接收") {task.cancelled=true;task.status="正在暂停…";repo.notifyChange()},Ui.margin(this,top=10))
            else if(task.status!="已完成")card.addView(Ui.button(this,if(task.cancelled)"继续接收" else "重试",true){
                val source=repo.remote.firstOrNull{repo.modelKey(it)==task.key} ?: repo.library().firstOrNull{it.optString("local_key")==task.key}
                if(repo.device==null){navigate(1)}else if(source==null){scannerResults();toast("请选择原来的模型，已接收部分会继续使用")}else download(source,task.role,false)
            },Ui.margin(this,top=10))
            else card.addView(Ui.link(this,"去我的模型查看"){navigate(0,false)})
            add(card,14)
        }
        if(repo.transfers.any{it.active})add(Ui.text(this,"接收时请保持 App 打开，完成后可离线查看。",11f,Ui.muted),20)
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
