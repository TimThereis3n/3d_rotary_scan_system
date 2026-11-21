package com.rotaryscan.companion

import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.file.Files

class GeometryReaderTest {
    private fun temporary(extension:String,block:(File)->Unit) {
        val file=Files.createTempFile("scan-model-", ".$extension").toFile()
        try { block(file) } finally { file.delete() }
    }
    @Test fun asciiRgbPreservesAxesAndMillimetres()=temporary("ply") { file ->
        file.writeText("ply\nformat ascii 1.0\nelement vertex 2\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n1 2 3 255 0 128\n11 22 33 0 255 0\n")
        val original=file.readBytes()
        val model=GeometryReader.read(file)
        assertFalse(model.mesh);assertEquals(2,model.sourceVertices)
        assertArrayEquals(floatArrayOf(1f,2f,3f),model.vertices.copyOfRange(0,3),0f)
        assertArrayEquals(floatArrayOf(10f,20f,30f),model.dimensions,0f)
        assertEquals(128f/255f,model.vertices[5],1e-6f)
        assertArrayEquals(original,file.readBytes())
    }
    @Test fun bigEndianAndExtraScalarProperties()=temporary("ply") { file ->
        val header="ply\nformat binary_big_endian 1.0\nelement vertex 1\nproperty double z\nproperty uchar confidence\nproperty float x\nproperty short y\nend_header\n".toByteArray()
        val body=ByteBuffer.allocate(15).order(ByteOrder.BIG_ENDIAN).putDouble(30.0).put(77).putFloat(10f).putShort(20).array()
        file.writeBytes(header+body)
        assertArrayEquals(floatArrayOf(10f,20f,30f),GeometryReader.read(file).vertices.copyOfRange(0,3),0f)
    }
    @Test fun meshTrianglesAndNormals()=temporary("ply") { file ->
        file.writeText("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n10 0 0\n0 10 0\n3 0 1 2\n")
        val model=GeometryReader.read(file)
        assertTrue(model.mesh);assertEquals(1,model.sourceFaces);assertEquals(3,model.count)
        assertEquals(1f,model.vertices[8],0f)
    }
    @Test fun meshKeepsEveryFaceAbovePointDisplayBudget()=temporary("ply") { file ->
        val faces=70_001
        file.bufferedWriter().use{out->
            out.write("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face $faces\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n10 0 0\n0 10 0\n")
            repeat(faces){out.write("3 0 1 2\n")}
        }
        val model=GeometryReader.read(file)
        assertEquals(faces*3,model.indices!!.size)
        assertEquals(3,model.count)
        assertEquals(faces,model.sourceFaces)
    }
    @Test fun outOfRangeMeshCannotReadMemory()=temporary("ply") { file ->
        file.writeText("ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n3 0 1 100\n")
        assertThrows(IllegalArgumentException::class.java){GeometryReader.read(file)}
    }
    @Test fun previewContractAndTruncation()=temporary("scn") { file ->
        val buffer=ByteBuffer.allocate(48).order(ByteOrder.LITTLE_ENDIAN)
        buffer.put("SCN1".toByteArray()).putInt(0).putInt(1)
        listOf(10f,20f,30f,1f,.5f,0f,0f,0f,0f).forEach{buffer.putFloat(it)}
        file.writeBytes(buffer.array())
        assertArrayEquals(floatArrayOf(10f,20f,30f),GeometryReader.read(file).bounds.copyOfRange(0,3),0f)
        file.writeBytes(buffer.array().copyOf(47))
        assertThrows(IllegalArgumentException::class.java){GeometryReader.read(file)}
    }
    @Test fun binaryStlCanStartWithSolid()=temporary("stl") { file ->
        val buffer=ByteBuffer.allocate(134).order(ByteOrder.LITTLE_ENDIAN)
        buffer.put("solid".toByteArray());buffer.position(80);buffer.putInt(1)
        listOf(0f,0f,1f,0f,0f,0f,10f,0f,0f,0f,10f,0f).forEach{buffer.putFloat(it)}
        buffer.putShort(0);file.writeBytes(buffer.array())
        val model=GeometryReader.read(file)
        assertTrue(model.mesh);assertEquals(1,model.sourceFaces);assertArrayEquals(floatArrayOf(10f,10f,0f),model.dimensions,0f)
    }
    @Test fun asciiStlAndNonfiniteRejection()=temporary("stl") { file ->
        file.writeText("solid model\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 10 0 0\nvertex 0 10 0\nendloop\nendfacet\nendsolid model\n")
        assertEquals(1,GeometryReader.read(file).sourceFaces)
        file.writeText(file.readText().replace("vertex 10 0 0","vertex NaN 0 0"))
        assertThrows(IllegalArgumentException::class.java){GeometryReader.read(file)}
    }
    @Test fun asciiStlWhitespaceExponentAndIncompleteTriangle()=temporary("stl") { file ->
        file.writeText("solid model\n facet normal 0 0 1\n outer loop\n\tVERTEX\t0\t0\t0\n vertex 1e1 0 0\n vertex 0 1.0E1 0\n endloop\n endfacet\nendsolid model")
        val geometry=GeometryReader.read(file)
        assertEquals(1,geometry.sourceFaces);assertEquals(3,geometry.count)
        assertArrayEquals(floatArrayOf(10f,10f,0f),geometry.dimensions,0f)
        file.appendText("\nvertex 0 0 1\n")
        assertThrows(IllegalArgumentException::class.java){GeometryReader.read(file)}
        file.writeText("vertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nvertex\n")
        assertThrows(IllegalArgumentException::class.java){GeometryReader.read(file)}
    }
    @Test fun displaySamplingKeepsFullDataBounds()=temporary("ply") { file ->
        val count=200_001
        file.bufferedWriter().use { out->
            out.write("ply\nformat ascii 1.0\nelement vertex $count\nproperty float x\nproperty float y\nproperty float z\nend_header\n")
            repeat(count){out.write("$it 0 0\n")}
        }
        val model=GeometryReader.read(file)
        assertEquals(count,model.sourceVertices);assertTrue(model.count<=GeometryReader.BUDGET)
        assertEquals(200_000f,model.bounds[3],0f)
    }
}
