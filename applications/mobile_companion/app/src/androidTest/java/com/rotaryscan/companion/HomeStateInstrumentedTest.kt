package com.rotaryscan.companion

import android.content.Intent
import android.graphics.Bitmap
import android.os.Build
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.ByteArrayInputStream
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

@RunWith(AndroidJUnit4::class)
class HomeStateInstrumentedTest {
    private val instrumentation=InstrumentationRegistry.getInstrumentation()
    private val context=instrumentation.targetContext
    private val repo=ModelRepository.get(context)
    private fun views(root:View):List<View> = listOf(root)+(if(root is ViewGroup)(0 until root.childCount).flatMap{views(root.getChildAt(it))}else emptyList())
    private fun label(activity:MainActivity,text:String):TextView? {
        var result:TextView?=null
        instrumentation.runOnMainSync { result=views(activity.window.decorView).filterIsInstance<TextView>().firstOrNull{it.text.toString()==text} }
        return result
    }
    private fun waitFor(activity:MainActivity,text:String) {
        val end=SystemClock.elapsedRealtime()+10000
        while(SystemClock.elapsedRealtime()<end) { instrumentation.waitForIdleSync();if(label(activity,text)!=null)return;SystemClock.sleep(100) }
        fail("Missing label: $text")
    }
    private fun click(activity:MainActivity,tag:String) {
        instrumentation.runOnMainSync { views(activity.window.decorView).first{it.tag==tag}.performClick() }
        instrumentation.waitForIdleSync()
    }
    private fun setState(device:Device?,state:ConnectionState) {
        // Offline presentation fixtures only; no real pairing, credentials or
        // network service is needed to inspect all three button states.
        instrumentation.runOnMainSync {
            ModelRepository::class.java.getDeclaredField("device").apply{isAccessible=true}.set(repo,device)
            ModelRepository::class.java.getDeclaredField("connectionState").apply{isAccessible=true}.set(repo,state)
            repo.notifyChange()
        }
        instrumentation.waitForIdleSync()
    }
    private fun screenshot(name:String) {
        instrumentation.waitForIdleSync();SystemClock.sleep(900)
        val image=instrumentation.uiAutomation.takeScreenshot()
        val folder=File(context.getExternalFilesDir(null),"verification/home-state").apply{mkdirs()}
        File(folder,name).outputStream().use{image.compress(Bitmap.CompressFormat.PNG,100,it)};image.recycle()
    }
    private fun checkTextFits(activity:MainActivity,text:String) {
        val view=label(activity,text) ?: throw AssertionError("Missing $text")
        instrumentation.runOnMainSync {
            assertTrue("Text has no layout",view.layout!=null && view.width>0 && view.height>0)
            assertTrue("Text clipped vertically: $text",view.layout.height<=view.height-view.compoundPaddingTop-view.compoundPaddingBottom)
            for(line in 0 until view.layout.lineCount) {
                assertEquals("Ellipsized: $text",0,view.layout.getEllipsisCount(line))
                assertTrue("Text clipped horizontally: $text",view.layout.getLineWidth(line)<=view.width-view.compoundPaddingLeft-view.compoundPaddingRight+1)
            }
        }
    }
    @Test fun localCountsAndSavedConnectionPresentation() {
        assertTrue("Fixture restricted to emulator",Build.HARDWARE in listOf("ranchu","goldfish"))
        val originalDevice=repo.device;val originalState=repo.connectionState
        repo.library().forEach{repo.delete(it)}
        setState(null,ConnectionState.NOT_PAIRED)
        val activity=instrumentation.startActivitySync(Intent(context,MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as MainActivity
        try {
            waitFor(activity,"本地已保存 0 个模型");checkTextFits(activity,"3D Scanner mobile");checkTextFits(activity,"本地已保存 0 个模型")
            screenshot("home-zero.png")
            for(index in 1..2) {
                val ply="ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\nend_header\n0 0 $index\n1 0 $index\n0 1 $index\n1 1 $index\n"
                val latch=CountDownLatch(1);var error:String?=null
                repo.importFile(ByteArrayInputStream(ply.toByteArray()),"ply","排版检查模型 $index") { value->error=value;latch.countDown() }
                assertTrue(latch.await(20,TimeUnit.SECONDS));assertNull(error,error)
                waitFor(activity,"本地已保存 $index 个模型")
            }
            screenshot("home-two.png")
            repo.delete(repo.library().first());waitFor(activity,"本地已保存 1 个模型");screenshot("home-one.png")
            val fixture=Device("https://127.0.0.1:1","Windows 扫描工作站","layout-fixture","0".repeat(64),"x".repeat(40))
            setState(fixture,ConnectionState.SAVED);click(activity,"nav_1")
            waitFor(activity,"○ 扫描仪已保存，点击连接");checkTextFits(activity,"连接扫描仪");checkTextFits(activity,"已保存一台扫描仪，可直接连接");screenshot("scanner-saved.png")
            setState(fixture,ConnectionState.CONNECTING);waitFor(activity,"正在连接…")
            assertFalse(label(activity,"正在连接…")!!.isEnabled);screenshot("scanner-connecting.png")
            setState(fixture,ConnectionState.CONNECTED);waitFor(activity,"查看扫描结果")
            assertTrue(label(activity,"查看扫描结果")!!.isEnabled);checkTextFits(activity,"查看扫描结果");screenshot("scanner-connected.png")
            setState(fixture,ConnectionState.ERROR);waitFor(activity,"连接扫描仪")
            assertNull(label(activity,"查看扫描结果"));screenshot("scanner-error.png")
        } finally {
            instrumentation.runOnMainSync{activity.finish()}
            repo.library().forEach{repo.delete(it)};setState(originalDevice,originalState)
        }
    }
}
