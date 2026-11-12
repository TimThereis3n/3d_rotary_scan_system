package com.rotaryscan.companion

import android.content.*
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.File
import java.io.FileNotFoundException

class ModelFileProvider:ContentProvider() {
    override fun onCreate()=true
    private fun file(uri:Uri):File {
        val parts=uri.pathSegments
        val base:File
        val file:File
        if(parts.size==3 && parts[0]=="model" && ModelRepository.safeKey(parts[1]) && parts[2] in listOf("original.ply","original.stl","preview.scn")) {
            base=File(requireNotNull(context).filesDir,"models/${parts[1]}"); file=File(base,parts[2])
        } else if(parts.size==2 && parts[0]=="capture" && parts[1].matches(Regex("capture-[0-9]+\\.png"))) {
            base=File(requireNotNull(context).cacheDir,"captures"); file=File(base,parts[1])
        } else throw FileNotFoundException("Invalid shared model")
        if(file.canonicalFile.parentFile!=base.canonicalFile || !file.isFile) throw FileNotFoundException("Missing shared model")
        return file
    }
    override fun openFile(uri:Uri,mode:String):ParcelFileDescriptor {
        if(mode!="r")throw FileNotFoundException("Read only")
        return ParcelFileDescriptor.open(file(uri),ParcelFileDescriptor.MODE_READ_ONLY)
    }
    override fun getType(uri:Uri)=when(file(uri).extension) { "png" -> "image/png"; "stl" -> "model/stl"; else -> "application/octet-stream" }
    override fun query(uri:Uri,projection:Array<out String>?,selection:String?,args:Array<out String>?,sort:String?):Cursor {
        val file=file(uri); val columns=projection ?: arrayOf(OpenableColumns.DISPLAY_NAME,OpenableColumns.SIZE)
        return MatrixCursor(columns).apply { addRow(columns.map { when(it){OpenableColumns.DISPLAY_NAME->file.name; OpenableColumns.SIZE->file.length();else->null} }) }
    }
    override fun insert(uri:Uri,values:ContentValues?):Uri?=throw UnsupportedOperationException()
    override fun delete(uri:Uri,selection:String?,args:Array<out String>?):Int=throw UnsupportedOperationException()
    override fun update(uri:Uri,values:ContentValues?,selection:String?,args:Array<out String>?):Int=throw UnsupportedOperationException()
    companion object {
        fun share(context:Context,file:File,key:String?=null) {
            val uri=Uri.Builder().scheme("content").authority("com.rotaryscan.companion.files")
                .apply { if(key!=null) { appendPath("model"); appendPath(key) } else appendPath("capture"); appendPath(file.name) }.build()
            val intent=Intent(Intent.ACTION_SEND).setType(if(file.extension=="png")"image/png" else if(file.extension=="stl")"model/stl" else "application/octet-stream")
                .putExtra(Intent.EXTRA_STREAM,uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            intent.clipData=ClipData.newRawUri("模型",uri)
            context.startActivity(Intent.createChooser(intent,"分享模型"))
        }
    }
}
