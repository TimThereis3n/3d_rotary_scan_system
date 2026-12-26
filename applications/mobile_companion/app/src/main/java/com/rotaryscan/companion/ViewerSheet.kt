package com.rotaryscan.companion

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.content.res.ColorStateList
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
                val limit=(resources.displayMetrics.heightPixels*.72f).toInt()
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
    fun section(label:String) {
        body.addView(Ui.text(context,label,12f,Ui.muted,true).apply {
            setPadding(d(4),d(8),d(4),d(2))
        })
    }
    fun action(label:String,icon:String,value:String?=null,selected:Boolean=false,action:()->Unit) {
        val row=Ui.row(context).apply {
            background=Ui.background(if(selected)Color.rgb(219,242,231) else Color.WHITE,d(16))
            setPadding(d(14),d(14),d(14),d(14));minimumHeight=d(62)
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
    fun toggle(label:String,icon:String,subtitle:String?=null,checked:Boolean,onChanged:(Boolean)->Unit) {
        val row=Ui.row(context).apply {
            background=Ui.background(Color.WHITE,d(16))
            setPadding(d(14),d(12),d(14),d(12));minimumHeight=d(64)
            isClickable=true;isFocusable=true
        }
        row.addView(SheetIcon(context,icon),LinearLayout.LayoutParams(d(36),d(36)))
        val textCol=Ui.column(context)
        textCol.addView(Ui.text(context,label,15f,Ui.ink,true))
        if(!subtitle.isNullOrBlank()) {
            textCol.addView(Ui.text(context,subtitle,12f,Ui.muted),Ui.margin(context,top=2))
        }
        row.addView(textCol,LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(12);marginEnd=d(10)})
        val stateColors=ColorStateList(
            arrayOf(intArrayOf(android.R.attr.state_checked),intArrayOf()),
            intArrayOf(Ui.teal,Color.rgb(203,214,220))
        )
        val thumbColors=ColorStateList(
            arrayOf(intArrayOf(android.R.attr.state_checked),intArrayOf()),
            intArrayOf(Color.WHITE,Color.WHITE)
        )
        val toggleView=Switch(context).apply {
            isChecked=checked
            showText=false
            thumbTintList=thumbColors
            trackTintList=stateColors
            contentDescription=label
            setOnCheckedChangeListener { _, isChecked -> onChanged(isChecked) }
        }
        row.setOnClickListener { toggleView.isChecked=!toggleView.isChecked }
        row.addView(toggleView,LinearLayout.LayoutParams(-2,-2))
        body.addView(row,Ui.margin(context,top=8))
    }
    fun slider(label:String,min:Float,max:Float,value:Float,format:(Float)->String,onChanged:(Float)->Unit) {
        val card=Ui.column(context).apply {
            background=Ui.background(Color.WHITE,d(16))
            setPadding(d(16),d(12),d(16),d(10))
        }
        val safeRange=(max-min).coerceAtLeast(1e-4f)
        val clamped=value.coerceIn(min,max)
        val top=Ui.row(context)
        top.addView(Ui.text(context,label,14f,Ui.ink,true),LinearLayout.LayoutParams(0,-2,1f))
        val valueText=Ui.text(context,format(clamped),13f,Ui.teal,true)
        top.addView(valueText)
        card.addView(top)
        val seek=SeekBar(context).apply {
            this.max=1000
            progress=((clamped-min)/safeRange*1000f).toInt().coerceIn(0,1000)
            progressTintList=ColorStateList.valueOf(Ui.teal)
            thumbTintList=ColorStateList.valueOf(Ui.teal)
            progressBackgroundTintList=ColorStateList.valueOf(Color.rgb(214,228,223))
            contentDescription=label
            setOnSeekBarChangeListener(object:SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(seekBar:SeekBar?,progress:Int,fromUser:Boolean) {
                    val current=min+(progress/1000f)*safeRange
                    valueText.text=format(current)
                    if(fromUser) onChanged(current)
                }
                override fun onStartTrackingTouch(seekBar:SeekBar?) {}
                override fun onStopTrackingTouch(seekBar:SeekBar?) {}
            })
        }
        card.addView(seek,Ui.margin(context,top=6))
        body.addView(card,Ui.margin(context,top=8))
    }
    fun statusBanner(title:String,detail:String,positive:Boolean) {
        val bg=if(positive)Color.rgb(225,246,235) else Color.rgb(254,243,199)
        val accent=if(positive)Color.rgb(21,128,61) else Color.rgb(180,83,9)
        val card=Ui.row(context).apply {
            background=Ui.background(bg,d(16))
            setPadding(d(14),d(14),d(14),d(14))
        }
        val badge=BannerBadge(context,positive,accent)
        card.addView(badge,LinearLayout.LayoutParams(d(36),d(36)))
        val col=Ui.column(context)
        col.addView(Ui.text(context,title,15f,accent,true))
        if(detail.isNotBlank()) col.addView(Ui.text(context,detail,12f,Ui.ink),Ui.margin(context,top=3))
        card.addView(col,LinearLayout.LayoutParams(0,-2,1f).apply{marginStart=d(12)})
        body.addView(card,Ui.margin(context,top=8))
    }
    fun property(label:String,value:String) {
        val row=Ui.row(context).apply{setPadding(d(16),d(14),d(16),d(14));background=Ui.background(Color.WHITE,d(14))}
        row.addView(Ui.text(context,label,14f,Ui.muted),LinearLayout.LayoutParams(0,-2,1f).apply{marginEnd=d(12)})
        row.addView(Ui.text(context,value,15f,Ui.ink,true))
        body.addView(row,Ui.margin(context,top=8))
    }
    fun message(text:String) {body.addView(Ui.text(context,text,14f,Ui.muted),Ui.margin(context,top=8))}
    fun primary(label:String,action:()->Unit={}) {
        body.addView(Ui.button(context,label,true){dismiss();action()},Ui.margin(context,top=18))
    }
    private fun d(value:Int)=Ui.dp(context,value)
}

private class BannerBadge @JvmOverloads constructor(context:Context,private val positive:Boolean=true,private val accent:Int=Ui.teal):View(context) {
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG)
    private val check=Path().apply{moveTo(11f,18.5f);lineTo(15.8f,23.2f);lineTo(25.2f,13.5f)}
    init {importantForAccessibility=IMPORTANT_FOR_ACCESSIBILITY_NO}
    override fun onDraw(canvas:Canvas) {
        canvas.save();canvas.scale(width/36f,height/36f)
        paint.style=Paint.Style.FILL;paint.color=Color.argb(40,Color.red(accent),Color.green(accent),Color.blue(accent))
        canvas.drawCircle(18f,18f,17f,paint)
        paint.style=Paint.Style.STROKE;paint.color=accent;paint.strokeWidth=2.3f;paint.strokeCap=Paint.Cap.ROUND;paint.strokeJoin=Paint.Join.ROUND
        if(positive) {
            canvas.drawPath(check,paint)
        } else {
            canvas.drawLine(18f,10.5f,18f,19.5f,paint)
            paint.style=Paint.Style.FILL
            canvas.drawCircle(18f,24.2f,1.6f,paint)
        }
        canvas.restore()
    }
}

private class SheetIcon @JvmOverloads constructor(context:Context,private val kind:String="info"):View(context) {
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG)
    private val shareNodes=floatArrayOf(11f,18f,25f,10f,25f,26f)
    private val colorDots=floatArrayOf(14f,13f,22f,14f,13f,21f,21f,23f)
    private val cube=Path().apply{moveTo(18f,7f);lineTo(28f,13f);lineTo(28f,24f);lineTo(18f,30f);lineTo(8f,24f);lineTo(8f,13f);close()}
    private val shield=Path().apply{moveTo(18f,7.5f);lineTo(27.5f,11.5f);lineTo(26.5f,20.5f);quadTo(24.5f,26.2f,18f,29f);quadTo(11.5f,26.2f,9.5f,20.5f);lineTo(8.5f,11.5f);close()}
    private val zebraClip=Path().apply{addCircle(18f,18f,9.5f,Path.Direction.CW)}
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
            "edl"->{
                canvas.drawCircle(18f,18f,9.5f,paint)
                paint.strokeWidth=1.3f
                canvas.drawArc(11.5f,11.5f,24.5f,24.5f,120f,190f,false,paint)
                paint.style=Paint.Style.FILL
                canvas.drawCircle(14.5f,14.5f,1.8f,paint)
                canvas.drawCircle(21.5f,15.5f,1.4f,paint)
                canvas.drawCircle(19f,22f,1.5f,paint)
            }
            "measure"->{
                canvas.save();canvas.rotate(-42f,18f,18f)
                canvas.drawRoundRect(7f,13.5f,29f,22.5f,2.2f,2.2f,paint)
                canvas.drawLine(12f,13.5f,12f,17.5f,paint)
                canvas.drawLine(16f,13.5f,16f,16.5f,paint)
                canvas.drawLine(20f,13.5f,20f,17.5f,paint)
                canvas.drawLine(24f,13.5f,24f,16.5f,paint)
                canvas.restore()
            }
            "clip"->{
                canvas.drawRoundRect(10f,9f,26f,27f,2f,2f,paint)
                paint.strokeWidth=2.0f
                canvas.drawLine(6.5f,18f,29.5f,18f,paint)
                paint.strokeWidth=1.3f
                canvas.drawLine(10f,13.5f,26f,13.5f,paint)
                canvas.drawLine(10f,22.5f,26f,22.5f,paint)
            }
            "health"->{
                canvas.drawPath(shield,paint)
                canvas.drawLine(13.5f,18f,16.8f,21.5f,paint)
                canvas.drawLine(16.8f,21.5f,23f,14.5f,paint)
            }
            "compare"->{
                canvas.drawCircle(14.5f,18f,7.5f,paint)
                paint.color=Color.rgb(180,100,24)
                canvas.drawCircle(21.5f,18f,7.5f,paint)
                paint.color=Ui.teal
            }
            "zebra"->{
                canvas.save()
                canvas.clipPath(zebraClip)
                paint.strokeWidth=2.2f
                canvas.drawLine(7f,15f,19f,3f,paint)
                canvas.drawLine(7f,22f,26f,3f,paint)
                canvas.drawLine(8f,28f,30f,6f,paint)
                canvas.drawLine(15f,29f,30f,14f,paint)
                canvas.restore()
                paint.strokeWidth=1.6f
                canvas.drawCircle(18f,18f,9.5f,paint)
            }
            else->{canvas.drawCircle(18f,18f,10f,paint);canvas.drawLine(18f,17f,18f,24f,paint);paint.style=Paint.Style.FILL;canvas.drawCircle(18f,12f,1.1f,paint)}
        }
        canvas.restore()
    }
}
