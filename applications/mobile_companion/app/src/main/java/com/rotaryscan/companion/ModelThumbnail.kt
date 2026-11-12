package com.rotaryscan.companion

import android.graphics.*
import java.io.File
import kotlin.math.*

/** Local orthographic thumbnail from the received geometry, never a source edit. */
object ModelThumbnail {
    fun write(geometry:Geometry,folder:File) {
        val bitmap=Bitmap.createBitmap(240,240,Bitmap.Config.ARGB_8888)
        try {
            val canvas=Canvas(bitmap);canvas.drawColor(Color.rgb(19,45,53))
            val paint=Paint(Paint.ANTI_ALIAS_FLAG)
            val centre=FloatArray(3){(geometry.bounds[it]+geometry.bounds[it+3])*.5f}
            val extent=max(geometry.dimensions.maxOrNull() ?: 1f,.00001f)
            val step=max(1,geometry.count/14_000)
            val points=(0 until geometry.count step step).map { i->
                val offset=i*9;val x=(geometry.vertices[offset]-centre[0])/extent
                val y=(geometry.vertices[offset+1]-centre[1])/extent
                val z=(geometry.vertices[offset+2]-centre[2])/extent
                val xx=x*.94f+z*.342f;val zz=-x*.342f+z*.94f
                floatArrayOf(120+xx*200,120+(y*.98f-zz*.17f)*200,zz,
                    geometry.vertices[offset+3],geometry.vertices[offset+4],geometry.vertices[offset+5])
            }.sortedByDescending{it[2]}
            for(point in points) {
                paint.color=Color.rgb((point[3].coerceIn(0f,1f)*255).toInt(),(point[4].coerceIn(0f,1f)*255).toInt(),(point[5].coerceIn(0f,1f)*255).toInt())
                canvas.drawCircle(point[0],point[1],if(geometry.mesh)1.7f else 1.15f,paint)
            }
            val temp=File(folder,"thumbnail.tmp")
            temp.outputStream().use{bitmap.compress(Bitmap.CompressFormat.PNG,100,it)}
            temp.renameTo(File(folder,"thumbnail.png"))
        }finally{bitmap.recycle()}
    }
}
