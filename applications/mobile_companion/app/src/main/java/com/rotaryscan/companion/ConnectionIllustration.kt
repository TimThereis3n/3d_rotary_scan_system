package com.rotaryscan.companion

import android.content.Context
import android.graphics.*
import android.view.View

/** A small labelled diagram, not a scannable connection code. */
class ConnectionIllustration(context:Context,private val step:Int):View(context) {
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG)
    override fun onDraw(canvas:Canvas) {
        val scale=minOf(width/320f,height/165f)
        canvas.save();canvas.translate((width-320*scale)*.5f,0f);canvas.scale(scale,scale)
        paint.color=Color.rgb(239,247,243);canvas.drawRoundRect(0f,0f,320f,height/scale,18f,18f,paint)
        paint.style=Paint.Style.STROKE;paint.strokeWidth=3f;paint.color=Ui.ink
        canvas.drawRoundRect(38f,37f,174f,115f,8f,8f,paint)
        canvas.drawLine(106f,115f,106f,126f,paint);canvas.drawLine(83f,126f,129f,126f,paint)
        canvas.drawRoundRect(224f,50f,269f,130f,7f,7f,paint)
        paint.color=Ui.teal
        if(step==0) {
            for(i in 0..2)canvas.drawArc(165f-i*8,21f-i*7,204f+i*8,60f+i*7,220f,100f,false,paint)
        } else {
            paint.style=Paint.Style.FILL
            canvas.drawRoundRect(126f,45f,166f,58f,3f,3f,paint)
            paint.color=Color.WHITE;paint.textSize=7f;canvas.drawText("连接手机",131f,54f,paint)
            paint.color=Ui.ink
            for(x in 0..4)for(y in 0..4)if((x+y)%3!=1)canvas.drawRect(91f+x*5,68f+y*5,94f+x*5,71f+y*5,paint)
            if(step==2) {
                paint.style=Paint.Style.STROKE;paint.color=Ui.teal;paint.strokeWidth=2f
                canvas.drawLine(181f,85f,216f,85f,paint);canvas.drawLine(208f,79f,216f,85f,paint);canvas.drawLine(208f,91f,216f,85f,paint)
                canvas.drawRoundRect(234f,72f,259f,100f,3f,3f,paint)
            }
        }
        paint.style=Paint.Style.FILL;paint.color=Ui.muted;paint.textSize=11f
        canvas.drawText("扫描仪",87f,147f,paint);canvas.drawText("手机",235f,147f,paint)
        canvas.restore()
    }
}
