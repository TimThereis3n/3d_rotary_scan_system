package com.rotaryscan.companion

import android.content.Intent
import android.content.IntentFilter
import android.graphics.Bitmap
import android.graphics.Color
import android.net.Uri
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

@RunWith(AndroidJUnit4::class)
@org.junit.FixMethodOrder(org.junit.runners.MethodSorters.NAME_ASCENDING)
class CompanionInstrumentedTest {
    private val instrumentation=InstrumentationRegistry.getInstrumentation()
    private val context=instrumentation.targetContext
    private val repo=ModelRepository.get(context)
    private fun await(timeout:Long=45,action:((String?)->Unit)->Unit) {
        val latch=CountDownLatch(1);var error:String?=null
        action { value->error=value;latch.countDown() }
        assertTrue("Async operation timed out",latch.await(timeout,TimeUnit.SECONDS))
        assertNull(error,error)
    }
    private fun configured():Device {
        val value=InstrumentationRegistry.getArguments().getString("pairingBase64") ?: throw AssertionError("Provide local pairing data to the test runner")
        return Device.parse(String(android.util.Base64.decode(value,android.util.Base64.NO_WRAP),Charsets.UTF_8))
    }
    @Test fun aPairDownloadVerifyOfflineAndShare() {
        val device=configured()
        await { done->repo.pair(device,done) }
        val deadline=SystemClock.elapsedRealtime()+15000
        while(repo.remote.isEmpty() && SystemClock.elapsedRealtime()<deadline)SystemClock.sleep(100)
        assertTrue("Expected published test models",repo.remote.isNotEmpty())
        val allModels=repo.remote.toList()
        assertTrue(allModels.any{it.getString("kind")=="mesh"})
        assertTrue(allModels.any{it.getString("kind")=="point_cloud"})
        for(model in allModels) {
        for(role in listOf("preview","original")) {
            await(90) {done->repo.download(model,role){file,error->
                if(error==null) {
                    assertNotNull(file)
                    assertEquals(model.getJSONObject("files").getJSONObject(role).getString("sha256"),ModelRepository.sha256(file!!))
                }
                done(error)
            }}
        }
        val saved=repo.library().first{it.getString("id")==model.getString("id")}
        val preview=repo.file(saved,"preview")!!
        val geometry=GeometryReader.read(preview)
        assertTrue(geometry.count>0)
        val original=repo.file(saved,"original")!!
        val originalGeometry=GeometryReader.read(original)
        assertEquals(model.getInt("vertices"),originalGeometry.sourceVertices)
        if(originalGeometry.mesh)assertEquals("Full mesh must keep every triangle",model.getInt("faces")*3,originalGeometry.indices?.size ?: originalGeometry.count)
        repo.edit(saved,"离线测试模型","毫米与源哈希已核验")
        val offline=repo.library().first{it.getString("local_key")==saved.getString("local_key")}
        assertEquals("离线测试模型",offline.getString("local_name"))
        assertEquals(model.getJSONObject("files").getJSONObject("original").getString("sha256"),ModelRepository.sha256(repo.file(offline,"original")!!))
        val uri=Uri.parse("content://com.rotaryscan.companion.files/model/${saved.getString("local_key")}/${original.name}")
        context.contentResolver.openInputStream(uri)!!.use{assertTrue(it.read()>=0)}
        try {context.contentResolver.openFileDescriptor(uri,"w");fail("Shared source must be read-only")}catch(_:Exception){}
        assertNotNull(repo.file(offline,"original"))
        // Exercise the actual client Range/If-Range path, not only the Python server.
        val bytes=original.readBytes()
        File(original.parentFile,original.name+".part").writeBytes(bytes.copyOf(bytes.size/3))
        assertTrue(original.delete())
        await(90){done->repo.download(model,"original"){_,error->done(error)}}
        assertArrayEquals(bytes,repo.file(offline,"original")!!.readBytes())
        repo.edit(offline,model.getString("name"),"模拟器下载、续传与源哈希核验通过")
        }
        val sourceModel=allModels.first{it.getString("kind")=="point_cloud"}
        val sourceFile=repo.file(repo.library().first{it.getString("id")==sourceModel.getString("id")},"original")!!
        val sourceHash=ModelRepository.sha256(sourceFile)
        await(90){done->repo.importFile(sourceFile.inputStream(),"ply","本地导入回归",done)}
        val imported=repo.library().first{it.getString("local_key")==sourceHash.take(40)}
        assertEquals(sourceHash,ModelRepository.sha256(repo.file(imported,"original")!!))
        repo.delete(imported)
        assertTrue("Deleting an imported copy must retain the downloaded source",sourceFile.isFile)
        repo.unpair()
        assertTrue(repo.library().size>=2)
    }
    @Test fun bCertificateAndIdentityMismatchRejected() {
        val device=configured()
        for(bad in listOf(device.copy(fingerprint="0".repeat(64)),device.copy(id="wrong-device"),device.copy(token="wrong-token-".repeat(4)))) {
            val latch=CountDownLatch(1);var error:String?=null
            repo.pair(bad){value->error=value;latch.countDown()}
            assertTrue(latch.await(20,TimeUnit.SECONDS));assertNotNull("Invalid device accepted",error)
        }
    }
    @Test fun cLifecycleAndRealOpenGlDemo() {
        val activity=instrumentation.startActivitySync(Intent(context,MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as MainActivity
        instrumentation.waitForIdleSync()
        val view=instrumentation.startActivitySync(Intent(context,ViewerActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("demo",true)) as ViewerActivity
        SystemClock.sleep(2500)
        val bitmap=instrumentation.uiAutomation.takeScreenshot()
        assertNotNull(bitmap)
        var colored=0
        for(y in bitmap.height/4 until bitmap.height*3/4 step 3)for(x in bitmap.width/5 until bitmap.width*4/5 step 3) {
            val c=bitmap.getPixel(x,y)
            if(Color.green(c)>100 && Color.green(c)>Color.red(c)*1.15 && Color.blue(c)>70)colored++
        }
        assertTrue("Rendered model pixels missing",colored>100)
        File(context.getExternalFilesDir(null),"verification").mkdirs()
        File(context.getExternalFilesDir(null),"verification/viewer-demo.png").outputStream().use{bitmap.compress(Bitmap.CompressFormat.PNG,100,it)}
        bitmap.recycle()
        instrumentation.runOnMainSync{view.recreate()}
        SystemClock.sleep(1800)
        assertNotNull(instrumentation.uiAutomation.takeScreenshot())
        instrumentation.runOnMainSync{activity.finish()}
    }
    @Test fun dRealPointCloudAndMeshPixels() {
        for(model in repo.library()) {
            val preview=if(model.getString("kind")=="mesh")repo.file(model,"original") ?: continue else repo.file(model,"preview") ?: continue
            val view=instrumentation.startActivitySync(Intent(context,ViewerActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra("key",model.getString("local_key")).putExtra("filename",preview.name)) as ViewerActivity
            val deadline=SystemClock.elapsedRealtime()+45000
            var loaded=false
            fun texts(root:View):List<String> = when(root) {
                is TextView -> listOf(root.text.toString())
                is ViewGroup -> (0 until root.childCount).flatMap{texts(root.getChildAt(it))}
                else -> emptyList()
            }
            while(!loaded && SystemClock.elapsedRealtime()<deadline) {
                instrumentation.runOnMainSync{loaded=views(view.window.decorView).any{it.contentDescription=="三维模型已加载"}}
                SystemClock.sleep(100)
            }
            assertTrue("Real model loading did not complete",loaded)
            SystemClock.sleep(750)
            val bitmap=instrumentation.uiAutomation.takeScreenshot()
            var colored=0
            for(y in bitmap.height/4 until bitmap.height*3/4 step 3)for(x in bitmap.width/5 until bitmap.width*4/5 step 3) {
                val color=bitmap.getPixel(x,y)
                if(Color.green(color)>75 && Color.green(color)>Color.red(color)*1.15 && Color.blue(color)>50)colored++
            }
            assertTrue("Real geometry not rendered: ${model.optString("kind")}",colored>100)
            val name=if(model.getString("kind")=="mesh")"viewer-real-mesh.png" else "viewer-real-cloud.png"
            File(context.getExternalFilesDir(null),"verification/$name").outputStream().use{bitmap.compress(Bitmap.CompressFormat.PNG,100,it)}
            bitmap.recycle();instrumentation.runOnMainSync{view.finish()}
        }
    }
    @Test fun eLocalQrAndCredentialValidation() {
        val text=configured().json().toString()
        val matrix=com.google.zxing.qrcode.QRCodeWriter().encode(text,com.google.zxing.BarcodeFormat.QR_CODE,640,640,
            mapOf(com.google.zxing.EncodeHintType.CHARACTER_SET to "UTF-8"))
        val pixels=IntArray(640*640){i->if(matrix[i%640,i/640])Color.BLACK else Color.WHITE}
        val source=com.google.zxing.RGBLuminanceSource(640,640,pixels)
        val decoded=com.google.zxing.MultiFormatReader().decode(com.google.zxing.BinaryBitmap(com.google.zxing.common.HybridBinarizer(source))).text
        assertEquals(configured(),Device.parse(decoded))
        for(bad in listOf(JSONObject(text).put("address","http://localhost:8443").toString(),JSONObject(text).put("version",9).toString())) {
            try{Device.parse(bad);fail("Invalid pairing accepted")}catch(_:IllegalArgumentException){}
        }
    }
    private fun views(root:View):List<View> = listOf(root)+if(root is ViewGroup)(0 until root.childCount).flatMap{views(root.getChildAt(it))}else emptyList()
    private fun waitUntil(message:String,timeout:Long=15000,condition:()->Boolean) {
        val deadline=SystemClock.elapsedRealtime()+timeout
        while(SystemClock.elapsedRealtime()<deadline){if(condition())return;SystemClock.sleep(100)}
        fail(message)
    }
    private fun tagged(activity:android.app.Activity,tag:String):View? {
        var result:View?=null
        instrumentation.runOnMainSync{result=views(activity.window.decorView).firstOrNull{it.tag==tag}}
        return result
    }
    private fun click(activity:android.app.Activity,tag:String) {
        val target=tagged(activity,tag) ?: throw AssertionError("Missing UI action $tag")
        instrumentation.runOnMainSync{target.performClick()};instrumentation.waitForIdleSync()
    }
    private fun dialogClick(text:String) {
        waitUntil("Dialog action unavailable: $text") {
            val nodes=instrumentation.uiAutomation.rootInActiveWindow?.findAccessibilityNodeInfosByText(text) ?: emptyList()
            val target=nodes.firstOrNull{it.text?.toString()==text}
            var clickable=target
            while(clickable!=null && !clickable.isClickable)clickable=clickable.parent
            clickable?.performAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK)==true
        }
        instrumentation.waitForIdleSync()
    }
    private fun screenshot(name:String) {
        // Wait for compositor presentation as well as the UI thread to become idle.
        instrumentation.waitForIdleSync();SystemClock.sleep(1200)
        val bitmap=instrumentation.uiAutomation.takeScreenshot()
        val folder=File(context.getExternalFilesDir(null),"verification").apply{mkdirs()}
        File(folder,name).outputStream().use{bitmap.compress(Bitmap.CompressFormat.PNG,100,it)};bitmap.recycle()
    }
    @Test fun fMinimalFirstLaunchAndNavigation() {
        repo.unpair();repo.library().forEach{repo.delete(it)}
        val activity=instrumentation.startActivitySync(Intent(context,MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as MainActivity
        instrumentation.waitForIdleSync()
        assertNotNull(tagged(activity,"home_primary"));assertNotNull(tagged(activity,"demo_model"))
        screenshot("ux-home.png")
        click(activity,"nav_2")
        var labels=emptyList<String>()
        instrumentation.runOnMainSync{labels=views(activity.window.decorView).filterIsInstance<TextView>().map{it.text.toString()}}
        assertTrue(labels.contains("暂时没有接收任务") || repo.transfers.isNotEmpty())
        click(activity,"nav_0");click(activity,"home_primary")
        assertEquals("先连同一个 Wi-Fi",(tagged(activity,"pair_step_title") as TextView).text.toString())
        assertNull("Other methods should be collapsed",tagged(activity,"pair_file"))
        screenshot("ux-connection-wifi.png")
        instrumentation.runOnMainSync{activity.finish()}
    }
    @Test fun gGuidedConnectionAndRecreation() {
        val activity=instrumentation.startActivitySync(Intent(context,MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("open_connection",true)) as MainActivity
        instrumentation.waitForIdleSync();click(activity,"pair_next")
        assertEquals("在扫描仪上打开连接码",(tagged(activity,"pair_step_title") as TextView).text.toString())
        screenshot("ux-connection-code.png")
        click(activity,"pair_next");assertNotNull(tagged(activity,"pair_scan"));assertNull(tagged(activity,"pair_file"))
        click(activity,"connection_help");dialogClick("知道了")
        click(activity,"other_methods");assertNotNull(tagged(activity,"pair_file"))
        val monitor=instrumentation.addMonitor(MainActivity::class.java.name,null,false)
        instrumentation.runOnMainSync{activity.recreate()}
        val recreated=instrumentation.waitForMonitorWithTimeout(monitor,10000) as? MainActivity
            ?: throw AssertionError("Recreated connection activity unavailable")
        instrumentation.removeMonitor(monitor);instrumentation.waitForIdleSync()
        assertNotNull(tagged(recreated,"pair_scan"));assertNotNull(tagged(recreated,"pair_file"))
        click(recreated,"other_methods");assertNull(tagged(recreated,"pair_file"))
        screenshot("ux-connection-scan.png")
        instrumentation.runOnMainSync{recreated.finish()}
    }
    @Test fun hPreviewDownloadAndShareWithoutReturningToLibrary() {
        await{done->repo.pair(configured(),done)}
        waitUntil("Published cloud unavailable"){repo.remote.any{it.optString("kind")=="point_cloud"}}
        val model=repo.remote.first{it.optString("kind")=="point_cloud"}
        await(90){done->repo.download(model,"preview"){_,error->done(error)}}
        val saved=repo.library().first{it.getString("id")==model.getString("id")}
        assertNull(repo.file(saved,"original"))
        context.getSharedPreferences("guidance",0).edit().clear().commit()
        val view=instrumentation.startActivitySync(Intent(context,ViewerActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            .putExtra("key",saved.getString("local_key")).putExtra("filename","preview.scn")) as ViewerActivity
        waitUntil("Viewer not ready"){tagged(view,"viewer_more")!=null}
        assertNotNull(tagged(view,"gesture_hint"));click(view,"dismiss_gesture");assertNull(tagged(view,"gesture_hint"))
        click(view,"viewer_display")
        assertTrue("Point size adjustment should be removed",instrumentation.uiAutomation.rootInActiveWindow.findAccessibilityNodeInfosByText("点大小").isEmpty())
        screenshot("ux-display-panel.png")
        dialogClick("颜色");screenshot("ux-color-panel.png");dialogClick("单色")
        click(view,"viewer_display");dialogClick("坐标轴")
        click(view,"viewer_display")
        assertTrue(instrumentation.uiAutomation.rootInActiveWindow.findAccessibilityNodeInfosByText("已关闭").isNotEmpty())
        dialogClick("标准视角");dialogClick("侧面");click(view,"viewer_reset")
        click(view,"viewer_more");screenshot("ux-more-panel.png");dialogClick("模型信息")
        assertTrue("Redundant preview paragraph should be removed",instrumentation.uiAutomation.rootInActiveWindow.findAccessibilityNodeInfosByText("点云预览抽样").isEmpty())
        screenshot("ux-info-panel.png");dialogClick("关闭")
        click(view,"viewer_more");dialogClick("操作帮助");dialogClick("知道了")
        screenshot("ux-viewer.png")
        val chooser=instrumentation.addMonitor(IntentFilter(Intent.ACTION_CHOOSER),android.app.Instrumentation.ActivityResult(0,null),true)
        try {
            click(view,"viewer_more");dialogClick("分享模型");dialogClick("下载完整模型并分享")
            waitUntil("Complete model should be downloaded and shared directly",90000){repo.file(saved,"original")!=null && instrumentation.checkMonitorHit(chooser,1)}
            assertEquals(model.getJSONObject("files").getJSONObject("original").getString("sha256"),ModelRepository.sha256(repo.file(saved,"original")!!))
        } finally {instrumentation.removeMonitor(chooser);instrumentation.runOnMainSync{view.finish()}}
        val home=instrumentation.startActivitySync(Intent(context,MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as MainActivity
        instrumentation.waitForIdleSync()
        var labels=emptyList<String>()
        instrumentation.runOnMainSync{labels=views(home.window.decorView).filterIsInstance<TextView>().map{it.text.toString()}}
        assertTrue(labels.contains("本地模型"));assertFalse(labels.contains("手机已保存"))
        screenshot("ux-library.png")
        instrumentation.runOnMainSync{home.finish()}
    }
}
