package com.rotaryscan.companion

import android.os.SystemClock
import android.os.Build
import android.content.Intent
import android.graphics.Bitmap
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.nio.ByteBuffer
import java.security.MessageDigest
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

@RunWith(AndroidJUnit4::class)
class GeometryPerformanceInstrumentedTest {
    @Test fun largeModelWaitMessageAndLoad() {
        assertTrue("Fixture restricted to emulator",Build.HARDWARE in listOf("ranchu","goldfish"))
        val instrumentation=InstrumentationRegistry.getInstrumentation();val context=instrumentation.targetContext
        val repo=ModelRepository.get(context);val key="d".repeat(40)
        val folder=File(repo.root,key);assertFalse("Fixture must not replace existing data",folder.exists());folder.mkdirs()
        val gate=CountDownLatch(1);val ready=CountDownLatch(2);var activity:ViewerActivity?=null
        try {
            File(context.getExternalFilesDir(null),"verification/cute-benchmark.stl").copyTo(File(folder,"original.stl"))
            File(folder,"model.json").writeText(JSONObject().put("local_key",key).put("name","cute 平底模型").put("kind","mesh").toString())
            repeat(2){repo.executor.execute{ready.countDown();gate.await(30,TimeUnit.SECONDS)}}
            assertTrue(ready.await(10,TimeUnit.SECONDS))
            val viewer=instrumentation.startActivitySync(Intent(context,ViewerActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra("key",key).putExtra("filename","original.stl")) as ViewerActivity
            activity=viewer;instrumentation.waitForIdleSync()
            fun views(root:View):List<View> = listOf(root)+(if(root is ViewGroup)(0 until root.childCount).flatMap{views(root.getChildAt(it))}else emptyList())
            instrumentation.runOnMainSync {
                val text=views(viewer.window.decorView).first{it.tag=="viewer_loading_message"} as TextView
                assertEquals("正在读取较大文件，请耐心等待",text.text.toString());assertTrue(text.isShown)
                assertTrue(text.layout.height<=text.height-text.compoundPaddingTop-text.compoundPaddingBottom)
            }
            fun screenshot(name:String) {
                val image=instrumentation.uiAutomation.takeScreenshot()
                val output=File(context.getExternalFilesDir(null),"verification/performance").apply{mkdirs()}
                File(output,name).outputStream().use{image.compress(Bitmap.CompressFormat.PNG,100,it)};image.recycle()
            }
            screenshot("large-model-wait.png");gate.countDown()
            val end=SystemClock.elapsedRealtime()+30000;var loaded=false
            while(!loaded && SystemClock.elapsedRealtime()<end) {
                instrumentation.runOnMainSync { loaded=views(viewer.window.decorView).any{it.contentDescription=="三维模型已加载"} }
                SystemClock.sleep(100)
            }
            assertTrue("Large model did not load",loaded);SystemClock.sleep(1500);screenshot("large-model-loaded.png")
            instrumentation.runOnMainSync { assertFalse(views(viewer.window.decorView).first{it.tag=="viewer_loading"}.isShown) }
            instrumentation.runOnMainSync {
                val surface=views(viewer.window.decorView).filterIsInstance<ModelSurface>().first();surface.wireframe=true;surface.requestRender()
            }
            SystemClock.sleep(1500);screenshot("large-model-wireframe.png")
        } finally {
            gate.countDown();activity?.let{instrumentation.runOnMainSync{it.finish()}};folder.deleteRecursively()
        }
    }
    @Test fun fullCuteMeshRead() {
        val context=InstrumentationRegistry.getInstrumentation().targetContext
        val phase=InstrumentationRegistry.getArguments().getString("phase","baseline")
        val format=InstrumentationRegistry.getArguments().getString("format","stl")
        require(phase in listOf("baseline","optimized"))
        require(format in listOf("stl","ply"))
        val folder=File(context.getExternalFilesDir(null),"verification/performance").apply{mkdirs()}
        val suffix=if(format=="ply")"-ply" else ""
        val source=File(context.getExternalFilesDir(null),"verification/cute-benchmark.$format")
        assertTrue("Provide the local cute STL fixture",source.isFile)
        val hashStart=SystemClock.elapsedRealtime()
        val sourceHash=ModelRepository.sha256(source)
        val hashMillis=SystemClock.elapsedRealtime()-hashStart
        val start=SystemClock.elapsedRealtime()
        val geometry=GeometryReader.read(source)
        val millis=SystemClock.elapsedRealtime()-start
        assertTrue(geometry.mesh);assertEquals(207154,geometry.sourceFaces);assertEquals(if(format=="ply")103581 else 207154*3,geometry.count)
        val digest=MessageDigest.getInstance("SHA-256")
        val bytes=ByteBuffer.allocate(12)
        for(i in 0 until geometry.count) {
            bytes.clear();for(axis in 0..2)bytes.putFloat(geometry.vertices[i*9+axis]);digest.update(bytes.array())
        }
        val coordinates=digest.digest().joinToString(""){"%02x".format(it)}
        val result=JSONObject().put("read_ms",millis).put("sha256_ms",hashMillis).put("source_sha256",sourceHash)
            .put("coordinate_sha256",coordinates).put("faces",geometry.sourceFaces).put("display_vertices",geometry.count)
            .put("bounds",JSONArray(geometry.bounds.map{it.toDouble()}))
        if(phase=="optimized") {
            val baseline=JSONObject(File(folder,"baseline$suffix.json").readText())
            for(key in listOf("source_sha256","coordinate_sha256","faces","display_vertices","bounds"))
                assertEquals("Full geometry changed: $key",baseline.get(key).toString(),result.get(key).toString())
        }
        File(folder,"$phase$suffix.json").writeText(result.toString(2))
        println("$phase $format read: $millis ms; SHA-256: $hashMillis ms; ${geometry.sourceFaces} faces")
    }
}
