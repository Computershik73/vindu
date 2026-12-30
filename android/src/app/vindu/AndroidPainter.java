package app.vindu;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import app.vindu.convert.Converter;
import java.io.ByteArrayOutputStream;
import java.io.IOException;

final class AndroidPainter implements Converter.Painter {
    @Override public byte[] icon(byte[] png, int argb, int size) throws IOException {
        Bitmap in = BitmapFactory.decodeByteArray(png, 0, png.length);
        if (in == null) throw new IOException("the logo is not a picture");
        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        if (argb != 0) c.drawColor(argb);
        // An adaptive icon shows the middle two thirds of its picture; an ordinary one the whole.
        float side = argb != 0 ? size : size * 2 / 3f, k = Math.min(side / in.getWidth(), side / in.getHeight());
        float w = in.getWidth() * k, h = in.getHeight() * k, x = (size - w) / 2, y = (size - h) / 2;
        c.drawBitmap(in, null, new RectF(x, y, x + w, y + h), new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        out.compress(Bitmap.CompressFormat.PNG, 100, o);
        in.recycle();
        out.recycle();
        return o.toByteArray();
    }
}
