package com.rotaryscan.companion

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.*
import android.graphics.drawable.ColorDrawable
import android.view.*
import android.widget.*

/** Small viewer panels share the app's cards and mint actions, without a new UI dependency. */
class ViewerSheet(activity:Activity,title:String):Dialog(activity,R.style.ViewerSheetTheme) {
    private val body=Ui.column(activity)
    init {
        val shell=Ui.column(activity).apply{setPadding(d(12),0,d(12),d(12))}
        val panel=Ui.column(activity).apply{background=Ui.background(Ui.paper,d(24));setPadding(d(18),d(12),d(18),d(18))}
        val handle=View(activity).apply{background=Ui.background(Color.rgb(199,218,211),d(3));importantForAccessibility=View.IMPORTANT_FOR_ACCESSIBILITY_NO}
        panel.addView(handle,LinearLayout.LayoutParams(d(38),d(4)).apply{gravity=Gravity.CENTER_HORIZONTAL;bottomMargin=d(16)})
        val heading=Ui.row(activity)
        heading.addView(Ui.text(activity,title,20f,Ui.ink,true),LinearLayout.LayoutParams(0,-2,1f))
        heading.addView(Ui.link(activity,"关闭"){dismiss()})
        panel.addView(heading,Ui.margin(activity,top=0))
        val content=object:ScrollView(activity) {
            override fun onMeasure(widthSpec:Int,heightSpec:Int) {
                val limit=(resources.displayMetrics.heightPixels*.66f).toInt()
                super.onMeasure(widthSpec,MeasureSpec.makeMeasureSpec(limit,MeasureSpec.AT_MOST))
            }
        }.apply{isFillViewport=false;isVerticalScrollBarEnabled=false;addView(body)}
        panel.addView(content,Ui.margin(activity,top=10));shell.addView(panel)
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setContentView(shell);setCanceledOnTouchOutside(true)
    }
    override fun show() {
        super.show()
        window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT));setLayout(-1,-2);setGravity(Gravity.BOTTOM)
            addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);setDimAmount(.5f)
        }
    }
    fun action(label:String,icon:String,value:String?=null,selected:Boolean=false,action:()->Unit) {
        val row=Ui.row(context).apply {
            background=Ui.background(if(selected)Color.rgb(219,242,231) else Color.WHITE,d(16))
            setPadding(d(14),d(14),d(14),d(14));minimumHeight=d(64)
            isClickable=true;isFocusable=true;isSelected=selected
            setOnClickListener{dismiss();action()}
        }
        row.addView(SheetIcon(context,icon),LinearLayout.LayoutParams(d(36),d(36)))
        val labelView=Ui.text(context,label,15f,Ui.ink,true)
        row.addView(labelView,LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(12);marginEnd=d(8)})
        row.addView(Ui.text(context,if(selected)"✓" else value ?: "›",if(value==null)20f else 12f,Ui.teal).apply{
            if(selected)contentDescription="已选择"
        })
        body.addView(row,Ui.margin(context,top=8))
    }
    fun property(label:String,value:String) {
        val row=Ui.row(context).apply{setPadding(d(16),d(15),d(16),d(15));background=Ui.background(Color.WHITE,d(14))}
        row.addView(Ui.text(context,label,14f,Ui.muted),LinearLayout.LayoutParams(0,-2,1f))
        row.addView(Ui.text(context,value,15f,Ui.ink,true))
        body.addView(row,Ui.margin(context,top=8))
    }
    fun message(text:String) {body.addView(Ui.text(context,text,14f,Ui.muted),Ui.margin(context,top=8))}
    fun primary(label:String,action:()->Unit={}) {
        body.addView(Ui.button(context,label,true){dismiss();action()},Ui.margin(context,top=18))
    }
    private fun d(value:Int)=Ui.dp(context,value)
}

private class SheetIcon @JvmOverloads constructor(context:Context,private val kind:String="info"):View(context) {
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG)
    private val shareNodes=floatArrayOf(11f,18f,25f,10f,25f,26f)
    private val colorDots=floatArrayOf(14f,13f,22f,14f,13f,21f,21f,23f)
    private val cube=Path().apply{moveTo(18f,7f);lineTo(28f,13f);lineTo(28f,24f);lineTo(18f,30f);lineTo(8f,24f);lineTo(8f,13f);close()}
    init {importantForAccessibility=IMPORTANT_FOR_ACCESSIBILITY_NO}
    override fun onDraw(canvas:Canvas) {
        canvas.save();canvas.scale(width/36f,height/36f)
        paint.style=Paint.Style.FILL;paint.color=Color.rgb(233,246,239)
        canvas.drawRoundRect(0f,0f,36f,36f,11f,11f,paint)
        paint.color=Ui.teal;paint.style=Paint.Style.STROKE;paint.strokeWidth=1.6f;paint.strokeCap=Paint.Cap.ROUND;paint.strokeJoin=Paint.Join.ROUND
        when(kind) {
            "share"->{
                canvas.drawLine(13f,17f,23f,11f,paint);canvas.drawLine(13f,19f,23f,25f,paint)
                for(i in shareNodes.indices step 2){paint.style=Paint.Style.FILL;paint.color=Color.rgb(233,246,239);canvas.drawCircle(shareNodes[i],shareNodes[i+1],3f,paint);paint.style=Paint.Style.STROKE;paint.color=Ui.teal;canvas.drawCircle(shareNodes[i],shareNodes[i+1],3f,paint)}
            }
            "capture"->{canvas.drawRoundRect(8f,12f,28f,27f,3f,3f,paint);canvas.drawCircle(18f,19f,4f,paint);canvas.drawLine(14f,9f,22f,9f,paint)}
            "color"->{canvas.drawCircle(18f,18f,10f,paint);paint.style=Paint.Style.FILL;for(i in colorDots.indices step 2)canvas.drawCircle(colorDots[i],colorDots[i+1],2f,paint)}
            "axes"->{canvas.drawLine(13f,25f,13f,9f,paint);canvas.drawLine(13f,25f,28f,25f,paint);canvas.drawLine(13f,25f,23f,15f,paint)}
            "view","mesh"->{canvas.drawPath(cube,paint);canvas.drawLine(8f,13f,18f,19f,paint);canvas.drawLine(28f,13f,18f,19f,paint);canvas.drawLine(18f,19f,18f,30f,paint)}
            else->{canvas.drawCircle(18f,18f,10f,paint);canvas.drawLine(18f,17f,18f,24f,paint);paint.style=Paint.Style.FILL;canvas.drawCircle(18f,12f,1.1f,paint)}
        }
        canvas.restore()
    }
}
