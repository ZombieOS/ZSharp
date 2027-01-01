package com.zombieos.zsharp.mobile

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Typeface
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.text.TextUtils

/** Rasterizes labels with Android system fonts for the SDL window renderer. */
internal object WindowText {
    // window_android.c resolves this static method by its JVM name and signature.
    @JvmStatic
    fun rasterize(
        utf8: ByteArray, width: Int, height: Int, fontSize: Int, argb: Int, options: Int
    ): IntArray? {
        if (width <= 0 || height <= 0 || width.toLong() * height > 4_194_304 || fontSize <= 0) {
            return null
        }
        val paint = TextPaint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG).apply {
            typeface = Typeface.create("sans-serif", Typeface.NORMAL)
            textSize = fontSize.toFloat()
            color = argb
        }
        val alignment = when (options and 3) {
            1 -> Layout.Alignment.ALIGN_CENTER
            2 -> Layout.Alignment.ALIGN_OPPOSITE
            else -> Layout.Alignment.ALIGN_NORMAL
        }
        val singleLine = (options and 4) != 0
        val text = String(utf8, Charsets.UTF_8)
        val value = if (singleLine) text.replace('\n', ' ').replace('\r', ' ') else text
        val builder = StaticLayout.Builder.obtain(value, 0, value.length, paint, width)
            .setAlignment(alignment)
            .setIncludePad(false)
        if (singleLine) builder.setMaxLines(1).setEllipsize(TextUtils.TruncateAt.END)
        val layout = builder.build()
        val bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        try {
            val canvas = Canvas(bitmap)
            if (singleLine) {
                val top = ((height - layout.height) / 2).coerceAtLeast(0)
                canvas.translate(0f, top.toFloat())
            }
            layout.draw(canvas)
            val pixels = IntArray(width * height)
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height)
            return pixels
        } finally {
            bitmap.recycle()
        }
    }
}
