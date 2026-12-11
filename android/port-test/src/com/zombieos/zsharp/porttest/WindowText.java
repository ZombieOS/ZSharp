package com.zombieos.zsharp.porttest;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Typeface;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.TextUtils;
import java.nio.charset.StandardCharsets;

/** Rasterizes labels with the Android system fonts for the SDL window renderer. */
final class WindowText {
    private WindowText() {}

    static int[] rasterize(byte[] utf8, int width, int height, int fontSize,
                           int argb, int options) {
        if (width <= 0 || height <= 0 || (long) width * height > 4_194_304 || fontSize <= 0) {
            return null;
        }
        String value = new String(utf8, StandardCharsets.UTF_8);
        TextPaint paint = new TextPaint(TextPaint.ANTI_ALIAS_FLAG | TextPaint.SUBPIXEL_TEXT_FLAG);
        paint.setTypeface(Typeface.create("sans-serif", Typeface.NORMAL));
        paint.setTextSize(fontSize);
        paint.setColor(argb);
        int alignment = options & 3;
        Layout.Alignment direction = alignment == 1 ? Layout.Alignment.ALIGN_CENTER
                : alignment == 2 ? Layout.Alignment.ALIGN_OPPOSITE : Layout.Alignment.ALIGN_NORMAL;
        boolean singleLine = (options & 4) != 0;
        if (singleLine) value = value.replace('\n', ' ').replace('\r', ' ');
        StaticLayout.Builder builder = StaticLayout.Builder
                .obtain(value, 0, value.length(), paint, width)
                .setAlignment(direction)
                .setIncludePad(false);
        if (singleLine) builder.setMaxLines(1).setEllipsize(TextUtils.TruncateAt.END);
        StaticLayout layout = builder.build();
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(bitmap);
            if (singleLine) canvas.translate(0, Math.max(0, (height - layout.getHeight()) / 2));
            layout.draw(canvas);
            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
            return pixels;
        } finally {
            bitmap.recycle();
        }
    }
}
