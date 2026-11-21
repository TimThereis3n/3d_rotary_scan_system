package com.rotaryscan.companion

import android.app.Activity
import android.content.Context
import android.graphics.*
import android.graphics.drawable.GradientDrawable
import android.view.*
import android.widget.*

object Ui {
    val ink=Color.rgb(24,48,58)
    val muted=Color.rgb(100,119,129)
    val mint=Color.rgb(137,233,197)
    val teal=Color.rgb(20,114,96)
    val paper=Color.rgb(243,246,248)
    fun dp(context:Context,value:Int)=(value*context.resources.displayMetrics.density+.5f).toInt()
    fun background(color:Int,radius:Int=18)=GradientDrawable().apply { setColor(color); cornerRadius=radius.toFloat() }
    fun text(context:Context,value:String,size:Float=14f,color:Int=ink,bold:Boolean=false)=TextView(context).apply {
        text=value; textSize=size; setTextColor(color); if(bold)setTypeface(null,Typeface.BOLD)
        setLineSpacing(dp(context,3).toFloat(),1f)
    }
    fun button(context:Context,label:String,primary:Boolean=false,action:()->Unit)=TextView(context).apply {
        text=label; textSize=14f; setTypeface(null,Typeface.BOLD); gravity=Gravity.CENTER
        setTextColor(if(primary)ink else teal); background=background(if(primary)mint else Color.rgb(232,242,238),dp(context,12))
        setPadding(dp(context,14),dp(context,13),dp(context,14),dp(context,13)); isClickable=true; isFocusable=true
        setOnClickListener { action() }
    }
    fun column(context:Context)=LinearLayout(context).apply { orientation=LinearLayout.VERTICAL }
    fun link(context:Context,label:String,action:()->Unit)=text(context,label,13f,teal,true).apply {
        gravity=Gravity.CENTER;setPadding(dp(context,8),dp(context,14),dp(context,8),dp(context,14))
        isClickable=true;isFocusable=true;setOnClickListener{action()}
    }
    fun step(context:Context,number:Int,title:String,description:String)=row(context).apply {
        val badge=text(context,number.toString(),14f,teal,true).apply{gravity=Gravity.CENTER;background=background(Color.rgb(231,243,238),dp(context,30))}
        addView(badge,LinearLayout.LayoutParams(dp(context,32),dp(context,32)))
        val content=column(context).apply {
            setPadding(dp(context,12),0,0,0);addView(text(context,title,14f,ink,true))
            addView(text(context,description,12f,muted),margin(context,top=4))
        }
        addView(content,LinearLayout.LayoutParams(0,-2,1f))
    }
    fun row(context:Context)=LinearLayout(context).apply { orientation=LinearLayout.HORIZONTAL; gravity=Gravity.CENTER_VERTICAL }
    fun margin(context:Context,width:Int=ViewGroup.LayoutParams.MATCH_PARENT,height:Int=ViewGroup.LayoutParams.WRAP_CONTENT,top:Int=10)=LinearLayout.LayoutParams(width,height).apply { topMargin=dp(context,top) }
    fun Activity.insets(view:View,dark:Boolean=false) {
        window.decorView.systemUiVisibility=if(dark)0 else View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR or View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR
        view.setOnApplyWindowInsetsListener { v,insets ->
            if(android.os.Build.VERSION.SDK_INT>=30) {
                val bars=insets.getInsets(WindowInsets.Type.systemBars())
                v.setPadding(bars.left,bars.top,bars.right,bars.bottom)
            } else {
                @Suppress("DEPRECATION")
                v.setPadding(insets.systemWindowInsetLeft,insets.systemWindowInsetTop,insets.systemWindowInsetRight,insets.systemWindowInsetBottom)
            }
            insets
        }
    }
    fun bytes(size:Long):String=when { size>=1024*1024 -> "%.1f MB".format(size/(1024.0*1024)); size>=1024 -> "%.0f KB".format(size/1024.0); else -> "$size B" }
}

/** Lightweight decorative model tile, never presented as an actual model thumbnail. */
class ModelGlyph(context:Context,private val mesh:Boolean):View(context) {
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG)
    override fun onDraw(canvas:Canvas) {
        canvas.drawColor(Color.rgb(19,45,53))
        paint.color=Color.rgb(117,218,184); paint.strokeWidth=1.2f*resources.displayMetrics.density
        val cx=width*.5f; val cy=height*.5f
        for(j in 0..13) {
            val y=(j/13f-.5f)*height*.72f
            val r=width*(.18f+.07f*kotlin.math.cos(y/height*7))
            for(i in 0..17) {
                val angle=i*Math.PI*2/18
                val x=cx+(r*kotlin.math.cos(angle)).toFloat()
                val yy=cy+y+(r*.25*kotlin.math.sin(angle)).toFloat()
                if(mesh && j<13) canvas.drawLine(x,yy,x+3,yy+height*.05f,paint) else canvas.drawCircle(x,yy,1.25f*resources.displayMetrics.density,paint)
            }
        }
    }
}
