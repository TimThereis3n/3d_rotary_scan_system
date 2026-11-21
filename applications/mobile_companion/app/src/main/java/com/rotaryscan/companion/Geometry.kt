package com.rotaryscan.companion

import java.io.*
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.*

data class Geometry(val vertices: FloatArray, val mesh: Boolean, val sourceVertices: Int,
                    val sourceFaces: Int, val bounds: FloatArray, val indices: IntArray? = null) {
    val count get() = vertices.size / 9
    val dimensions get() = FloatArray(3) { bounds[it + 3] - bounds[it] }
}

/** All stored coordinates are source millimetres; only the renderer normalizes. */
object GeometryReader {
    const val BUDGET = 200_000
    private const val MAX_VERTICES = 5_000_000
    private val sizes = mapOf("char" to 1, "int8" to 1, "uchar" to 1, "uint8" to 1,
        "short" to 2, "int16" to 2, "ushort" to 2, "uint16" to 2,
        "int" to 4, "int32" to 4, "uint" to 4, "uint32" to 4,
        "float" to 4, "float32" to 4, "double" to 8, "float64" to 8)

    fun read(file: File): Geometry = when (file.extension.lowercase()) {
        "scn" -> preview(file)
        "ply" -> ply(file)
        "stl" -> stl(file)
        else -> throw IOException("支持 PLY 点云、PLY 网格和 STL 模型")
    }

    private fun preview(file: File): Geometry {
        DataInputStream(BufferedInputStream(FileInputStream(file))).use { input ->
            val magic = ByteArray(4); input.readFully(magic)
            require(String(magic, Charsets.US_ASCII) == "SCN1") { "预览格式无效" }
            val mode = Integer.reverseBytes(input.readInt())
            val count = Integer.reverseBytes(input.readInt())
            require(mode in 0..1 && count in 1..600_000 && (mode == 0 || count % 3 == 0)) { "预览数据超限或不完整" }
            require(file.length() == 12L + count * 36L) { "预览文件长度不匹配" }
            val data = FloatArray(count * 9)
            for (i in data.indices) data[i] = Float.fromBits(Integer.reverseBytes(input.readInt()))
            require(data.all { it.isFinite() }) { "模型包含无效坐标" }
            return Geometry(data, mode == 1, count, if (mode == 1) count / 3 else 0, bounds(data, 9))
        }
    }

    private data class Property(val type: String, val name: String, val listType: String? = null)
    private data class Element(val name: String, val count: Int, val properties: MutableList<Property> = mutableListOf())

    private fun ply(file: File): Geometry {
        BufferedInputStream(FileInputStream(file), 128 * 1024).use { input ->
            require(line(input) == "ply") { "PLY 文件头无效" }
            val elements = mutableListOf<Element>()
            var encoding = ""
            var ended = false
            repeat(2048) {
                if (!ended) {
                    val parts = line(input).trim().split(Regex("\\s+"))
                    when (parts[0]) {
                        "format" -> encoding = parts[1]
                        "element" -> elements.add(Element(parts[1], parts[2].toInt()))
                        "property" -> {
                            require(elements.isNotEmpty()) { "PLY 元素定义缺失" }
                            elements.last().properties.add(if (parts[1] == "list") Property(parts[2], parts[4], parts[3]) else Property(parts[1], parts[2]))
                        }
                        "end_header" -> ended = true
                    }
                }
            }
            require(ended && encoding in listOf("ascii", "binary_little_endian", "binary_big_endian")) { "暂不支持此 PLY 编码" }
            require(elements.firstOrNull()?.name == "vertex" && elements.all { it.name in listOf("vertex", "face") } && elements.map { it.name }.distinct().size == elements.size) { "PLY 元素布局暂不支持" }
            val vertexElement = elements.first()
            require(vertexElement.count in 1..MAX_VERTICES && vertexElement.properties.map { it.name }.containsAll(listOf("x", "y", "z"))) { "PLY 顶点数量或 XYZ 字段无效" }
            val faceCount = elements.find { it.name == "face" }?.count ?: 0
            require(faceCount in 0..3_000_000) { "网格面数超限" }
            val mesh = faceCount > 0
            require(!mesh || (vertexElement.count<=1_000_000 && faceCount<=1_000_000)) { "网格超出完整显示预算，请先在桌面简化到100万顶点/面以内" }
            val stride = max(1, ceil(vertexElement.count.toDouble() / BUDGET).toInt())
            val positions = FloatArray(if (mesh) vertexElement.count * 3 else 0)
            val colors = FloatArray(if (mesh) vertexElement.count * 3 else 0)
            val normals = FloatArray(if (mesh) vertexElement.count * 3 else 0)
            val triangleIndices = if(mesh)IntArray(faceCount*3) else null
            val output = Floats(if (mesh) 9 else min(vertexElement.count, BUDGET) * 9)
            val bounds = floatArrayOf(Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY,
                Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY)
            val reader = Scalars(input, encoding)
            val v = FloatArray(3)
            val c = floatArrayOf(.40f, .87f, .73f)
            for (i in 0 until vertexElement.count) {
                for (p in vertexElement.properties) {
                    require(p.listType == null) { "暂不支持顶点列表属性" }
                    val value = reader.value(p.type).toFloat()
                    when (p.name) {
                        "x" -> v[0] = value; "y" -> v[1] = value; "z" -> v[2] = value
                        "red" -> c[0] = (value / 255f).coerceIn(0f, 1f)
                        "green" -> c[1] = (value / 255f).coerceIn(0f, 1f)
                        "blue" -> c[2] = (value / 255f).coerceIn(0f, 1f)
                    }
                }
                checkVertex(v)
                for (j in 0..2) { bounds[j] = min(bounds[j], v[j]); bounds[j+3] = max(bounds[j+3], v[j]) }
                if (mesh) { v.copyInto(positions, i*3); c.copyInto(colors, i*3) }
                else if (i % stride == 0) output.vertex(v, c)
            }
            elements.find { it.name == "face" }?.let { element ->
                repeat(element.count) { face ->
                    var indices: IntArray? = null
                    for (p in element.properties) {
                        if (p.listType != null) {
                            val n = reader.value(p.type).toInt()
                            require(n in 0..4096) { "网格列表长度无效" }
                            val ids = IntArray(n) { reader.value(p.listType).toInt() }
                            if (p.name in listOf("vertex_indices", "vertex_index")) indices = ids
                        } else reader.value(p.type)
                    }
                    val ids = indices ?: throw IOException("网格缺少顶点索引")
                    require(ids.size == 3 && ids.all { it in 0 until vertexElement.count }) { "仅支持有效的三角形网格" }
                    if (mesh) {
                        val a=ids[0]*3;val b=ids[1]*3;val cIndex=ids[2]*3
                        val ux=positions[b]-positions[a];val uy=positions[b+1]-positions[a+1];val uz=positions[b+2]-positions[a+2]
                        val vx=positions[cIndex]-positions[a];val vy=positions[cIndex+1]-positions[a+1];val vz=positions[cIndex+2]-positions[a+2]
                        var nx=uy*vz-uz*vy;var ny=uz*vx-ux*vz;var nz=ux*vy-uy*vx
                        val length=sqrt((nx*nx).toDouble()+(ny*ny).toDouble()+(nz*nz).toDouble()).toFloat()
                        if(length>1e-20f) { nx/=length;ny/=length;nz/=length } else { nx=0f;ny=0f;nz=1f }
                        for (j in 0..2) {
                            triangleIndices!![face*3+j]=ids[j]
                            val offset=ids[j]*3;normals[offset]+=nx;normals[offset+1]+=ny;normals[offset+2]+=nz
                        }
                    }
                }
            }
            if(mesh) {
                val full=FloatArray(vertexElement.count*9)
                for(i in 0 until vertexElement.count) {
                    positions.copyInto(full,i*9,i*3,i*3+3);colors.copyInto(full,i*9+3,i*3,i*3+3)
                    val length=sqrt((0..2).sumOf{(normals[i*3+it]*normals[i*3+it]).toDouble()}).toFloat()
                    for(axis in 0..2)full[i*9+6+axis]=if(length>1e-20f)normals[i*3+axis]/length else if(axis==2)1f else 0f
                }
                return Geometry(full,true,vertexElement.count,faceCount,bounds,triangleIndices)
            }
            return Geometry(output.toArray(), false, vertexElement.count, 0, bounds)
        }
    }

    private fun stl(file: File): Geometry {
        val output = Floats(min(300_000L,max(1L,file.length()/200)).toInt()*27)
        val bounds = floatArrayOf(Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY,
            Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY)
        var faces = 0
        val vertices=FloatArray(9)
        fun triangle() {
            require(faces<300_000) { "STL超出完整显示预算，请先简化到30万面以内" }
            for(i in vertices.indices) {
                val value=vertices[i];require(value.isFinite() && abs(value)<=1e9f) { "无效的模型坐标" }
                val axis=i%3;bounds[axis]=min(bounds[axis],value);bounds[axis+3]=max(bounds[axis+3],value)
            }
            output.triangle(vertices);faces++
        }
        RandomAccessFile(file, "r").use { input ->
            var binaryCount = -1
            if (file.length() >= 84) { input.seek(80); binaryCount = Integer.reverseBytes(input.readInt()) }
            if (binaryCount >= 0 && file.length() == 84L + binaryCount * 50L) {
                require(binaryCount in 1..1_666_666) { "STL 面数超限" }
                require(binaryCount<=300_000) { "STL超出完整显示预算，请先简化到30万面以内" }
                DataInputStream(BufferedInputStream(FileInputStream(file),256*1024)).use { buffered ->
                    buffered.skipBytes(84)
                    val record=ByteArray(50);val values=ByteBuffer.wrap(record).order(ByteOrder.LITTLE_ENDIAN)
                    repeat(binaryCount) {
                        buffered.readFully(record)
                        for(i in vertices.indices)vertices[i]=values.getFloat(12+i*4)
                        triangle()
                    }
                }
            } else {
                // Read every face once. Ignore non-vertex lines without
                // allocating a regex or token list for each normal/keyword.
                var used=0
                file.bufferedReader(Charsets.US_ASCII,256*1024).use { reader ->
                    reader.forEachLine { line ->
                        var offset=0
                        while(offset<line.length && line[offset].isWhitespace())offset++
                        if(line.regionMatches(offset,"vertex",0,6,true) && (offset+6==line.length || offset+6<line.length && line[offset+6].isWhitespace())) {
                            offset+=6
                            repeat(3) {
                                while(offset<line.length && line[offset].isWhitespace())offset++
                                val start=offset
                                while(offset<line.length && !line[offset].isWhitespace())offset++
                                require(offset>start && offset-start<=128) { "STL 坐标无效" }
                                vertices[used++]=line.substring(start,offset).toFloat()
                            }
                            while(offset<line.length && line[offset].isWhitespace())offset++
                            require(offset==line.length) { "STL 坐标无效" }
                            if(used==9) { triangle();used=0 }
                        }
                    }
                }
                require(used==0) { "STL 顶点无效" }
            }
        }
        require(faces > 0) { "STL 没有三角形" }
        return Geometry(output.toArray(), true, faces*3, faces, bounds)
    }

    private fun checkVertex(v: FloatArray) { require(v.all { it.isFinite() && abs(it) <= 1e9f }) { "无效的模型坐标" } }
    private fun line(input: InputStream): String {
        val output = ByteArrayOutputStream()
        while (true) { val b = input.read(); if (b < 0) throw EOFException("文件不完整"); if (b == 10) break; output.write(b); require(output.size() <= 8192) { "PLY 文件头过长" } }
        return output.toString("US-ASCII").trimEnd('\r')
    }
    private fun bounds(data: FloatArray, stride: Int): FloatArray = FloatArray(6) { i ->
        var v = if (i < 3) Float.POSITIVE_INFINITY else Float.NEGATIVE_INFINITY
        for (j in i%3 until data.size step stride) v = if (i < 3) min(v, data[j]) else max(v, data[j])
        v
    }
    private class Scalars(val input: InputStream, val encoding: String) {
        private val bytes = ByteArray(8)
        private val buffer=ByteBuffer.wrap(bytes).order(if(encoding=="binary_big_endian")ByteOrder.BIG_ENDIAN else ByteOrder.LITTLE_ENDIAN)
        fun value(type: String): Double {
            val size = sizes[type] ?: throw IOException("不支持的 PLY 字段类型")
            if (encoding == "ascii") {
                val word = StringBuilder()
                var c: Int
                do { c = input.read(); if (c < 0) throw EOFException("PLY 数据不完整") } while (c <= 32)
                while (c > 32) { word.append(c.toChar()); require(word.length <= 128); c = input.read() }
                val number=word.toString().toDouble()
                if(type !in listOf("float","float32","double","float64"))require(number.isFinite() && number==floor(number)) { "PLY 整数字段无效" }
                return number
            }
            var offset = 0
            while (offset < size) { val n = input.read(bytes, offset, size-offset); if (n < 0) throw EOFException("PLY 数据不完整"); offset += n }
            buffer.position(0)
            return when (type) {
                "char", "int8" -> buffer.get().toDouble(); "uchar", "uint8" -> (buffer.get().toInt() and 255).toDouble()
                "short", "int16" -> buffer.short.toDouble(); "ushort", "uint16" -> (buffer.short.toInt() and 65535).toDouble()
                "int", "int32" -> buffer.int.toDouble(); "uint", "uint32" -> (buffer.int.toLong() and 0xffffffffL).toDouble()
                "float", "float32" -> buffer.float.toDouble(); else -> buffer.double
            }
        }
    }
    private class Floats(initial: Int) {
        private var data = FloatArray(max(initial, 9)); private var used = 0
        fun vertex(p: FloatArray, c: FloatArray, n: FloatArray = floatArrayOf(0f,0f,0f)) {
            if (used+9 > data.size) data = data.copyOf(max(used+9, data.size*2))
            p.copyInto(data, used); c.copyInto(data, used+3); n.copyInto(data, used+6); used += 9
        }
        fun toArray() = data.copyOf(used)
        fun triangle(v:FloatArray) {
            if(used+27>data.size)data=data.copyOf(max(used+27,data.size*2))
            val ux=v[3]-v[0];val uy=v[4]-v[1];val uz=v[5]-v[2]
            val vx=v[6]-v[0];val vy=v[7]-v[1];val vz=v[8]-v[2]
            var nx=uy*vz-uz*vy;var ny=uz*vx-ux*vz;var nz=ux*vy-uy*vx
            val length=sqrt((nx*nx).toDouble()+(ny*ny).toDouble()+(nz*nz).toDouble()).toFloat()
            if(length>1e-20f) { nx/=length;ny/=length;nz/=length } else { nx=0f;ny=0f;nz=1f }
            for(i in 0..2) {
                val offset=used+i*9
                data[offset]=v[i*3];data[offset+1]=v[i*3+1];data[offset+2]=v[i*3+2]
                data[offset+3]=.40f;data[offset+4]=.87f;data[offset+5]=.73f
                data[offset+6]=nx;data[offset+7]=ny;data[offset+8]=nz
            }
            used+=27
        }
    }
    private fun normal(a: FloatArray, b: FloatArray, c: FloatArray): FloatArray {
        val u = FloatArray(3) { b[it]-a[it] }; val v = FloatArray(3) { c[it]-a[it] }
        val n = floatArrayOf(u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
        val length = sqrt(n.sumOf { (it*it).toDouble() }).toFloat()
        return if (length > 1e-20f) FloatArray(3) { n[it]/length } else floatArrayOf(0f,0f,1f)
    }

    fun demo(): Geometry {
        val output = Floats(50_000*9)
        for (j in 0..170) {
            val y = (j/170f - .5f)*80f
            val radius = 15f + 8f*cos(y*.065f) + 2f*sin(y*.13f)
            for (i in 0 until 300) {
                val theta = i*2.0*PI/300
                val r = radius + .45f*cos(theta*20 + y*.09)
                output.vertex(floatArrayOf((r*cos(theta)).toFloat(), y, (r*sin(theta)).toFloat()),
                    floatArrayOf(.35f+j/500f, .85f, .73f))
            }
        }
        val data = output.toArray()
        return Geometry(data, false, data.size/9, 0, bounds(data,9))
    }
}
