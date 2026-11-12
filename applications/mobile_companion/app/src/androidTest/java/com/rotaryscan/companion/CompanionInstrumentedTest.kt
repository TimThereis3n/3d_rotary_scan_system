package com.rotaryscan.companion

import android.content.Intent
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
                instrumentation.runOnMainSync{loaded=texts(view.window.decorView).any{it.contains("源 ") && it.contains("显示 ")}}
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
}
