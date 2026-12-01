package dev.motoko.lts;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/** Small stroke icon set. Drawn, not glyphs, so the controls never read as text. */
public final class MoIcon extends View {
    public static final int GEAR = 0;
    public static final int SPARK = 1;
    public static final int SEND = 2;
    public static final int ATTACH = 3;
    public static final int BACK = 4;
    public static final int TRASH = 5;
    public static final int CODE = 6;
    public static final int CLOSE = 7;
    public static final int PLUS = 8;
    public static final int MENU = 9;

    private final int type;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private Runnable action;
    private float downX, downY;

    public MoIcon(Context c, int type, int color, int sizeDp) {
        super(c);
        this.type = type;
        paint.setColor(color);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(dp(1.7f));
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
        int pad = (int) dp(9);
        setPadding(pad, pad, pad, pad);
        setContentDescription(name(type));
        setBackgroundColor(Color.TRANSPARENT);
    }

    public MoIcon action(Runnable r) {
        this.action = r;
        setClickable(true);
        setFocusable(true);
        return this;
    }

    private static String name(int type) {
        switch (type) {
            case GEAR: return "settings";
            case SPARK: return "agent";
            case SEND: return "send";
            case ATTACH: return "attach";
            case BACK: return "back";
            case TRASH: return "clear";
            case CODE: return "code";
            case CLOSE: return "close";
            case MENU: return "menu";
            default: return "add";
        }
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float w = getWidth(), h = getHeight();
        float cx = w / 2f, cy = h / 2f;
        float r = Math.min(w, h) / 2f - dp(11);
        Path p = new Path();
        switch (type) {
            case GEAR: {
                for (int i = 0; i < 16; i++) {
                    double a = -Math.PI / 2 + Math.PI * 2 * i / 16;
                    float rr = (i % 2 == 0) ? r + dp(7) : r + dp(1);
                    float x = cx + (float) Math.cos(a) * rr;
                    float y = cy + (float) Math.sin(a) * rr;
                    if (i == 0) p.moveTo(x, y); else p.lineTo(x, y);
                }
                p.close();
                canvas.drawPath(p, paint);
                canvas.drawCircle(cx, cy, r * 0.34f, paint);
                break;
            }
            case SPARK: {
                p.moveTo(cx, cy - r - dp(2));
                p.cubicTo(cx + dp(2), cy - dp(4), cx + dp(4), cy - dp(2), cx + r + dp(2), cy);
                p.cubicTo(cx + dp(4), cy + dp(2), cx + dp(2), cy + dp(4), cx, cy + r + dp(2));
                p.cubicTo(cx - dp(2), cy + dp(4), cx - dp(4), cy + dp(2), cx - r - dp(2), cy);
                p.cubicTo(cx - dp(4), cy - dp(2), cx - dp(2), cy - dp(4), cx, cy - r - dp(2));
                p.close();
                canvas.drawPath(p, paint);
                canvas.drawCircle(cx, cy, dp(1.8f), paint);
                break;
            }
            case SEND: {
                p.moveTo(cx - r, cy - r * 0.75f);
                p.lineTo(cx + r, cy);
                p.lineTo(cx - r, cy + r * 0.75f);
                p.lineTo(cx - r * 0.55f, cy);
                p.close();
                canvas.drawPath(p, paint);
                break;
            }
            case ATTACH: {
                RectF oval = new RectF(cx - r * 0.45f, cy - r * 0.7f, cx + r * 0.55f, cy + r * 0.7f);
                p.addOval(oval, Path.Direction.CW);
                p.moveTo(cx - r * 0.25f, cy + r * 0.5f);
                p.lineTo(cx - r * 0.25f, cy - r * 0.25f);
                p.cubicTo(cx - r * 0.25f, cy - r * 0.7f, cx + r * 0.5f, cy - r * 0.7f,
                        cx + r * 0.5f, cy - r * 0.25f);
                p.lineTo(cx + r * 0.5f, cy + r * 0.4f);
                canvas.drawPath(p, paint);
                break;
            }
            case BACK: {
                p.moveTo(cx + r * 0.45f, cy - r * 0.8f);
                p.lineTo(cx - r * 0.45f, cy);
                p.lineTo(cx + r * 0.45f, cy + r * 0.8f);
                canvas.drawPath(p, paint);
                break;
            }
            case TRASH: {
                canvas.drawLine(cx - r * 0.8f, cy - r * 0.55f, cx + r * 0.8f, cy - r * 0.55f, paint);
                p.moveTo(cx - r * 0.55f, cy - r * 0.55f);
                p.lineTo(cx - r * 0.45f, cy + r * 0.8f);
                p.lineTo(cx + r * 0.45f, cy + r * 0.8f);
                p.lineTo(cx + r * 0.55f, cy - r * 0.55f);
                canvas.drawPath(p, paint);
                canvas.drawLine(cx - r * 0.2f, cy - r * 0.8f, cx + r * 0.2f, cy - r * 0.8f, paint);
                break;
            }
            case CODE: {
                p.moveTo(cx - r * 0.25f, cy - r * 0.6f);
                p.lineTo(cx - r * 0.85f, cy);
                p.lineTo(cx - r * 0.25f, cy + r * 0.6f);
                p.moveTo(cx + r * 0.25f, cy - r * 0.6f);
                p.lineTo(cx + r * 0.85f, cy);
                p.lineTo(cx + r * 0.25f, cy + r * 0.6f);
                canvas.drawPath(p, paint);
                break;
            }
            case CLOSE: {
                canvas.drawLine(cx - r * 0.55f, cy - r * 0.55f, cx + r * 0.55f, cy + r * 0.55f, paint);
                canvas.drawLine(cx + r * 0.55f, cy - r * 0.55f, cx - r * 0.55f, cy + r * 0.55f, paint);
                break;
            }
            case PLUS: {
                canvas.drawLine(cx - r * 0.6f, cy, cx + r * 0.6f, cy, paint);
                canvas.drawLine(cx, cy - r * 0.6f, cx, cy + r * 0.6f, paint);
                break;
            }
            case MENU: {
                canvas.drawLine(cx - r * 0.7f, cy - r * 0.48f, cx + r * 0.7f, cy - r * 0.48f, paint);
                canvas.drawLine(cx - r * 0.7f, cy, cx + r * 0.7f, cy, paint);
                canvas.drawLine(cx - r * 0.7f, cy + r * 0.48f, cx + r * 0.7f, cy + r * 0.48f, paint);
                break;
            }
            default: break;
        }
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!isClickable()) return false;
        switch (e.getAction()) {
            case MotionEvent.ACTION_DOWN:
                downX = e.getX(); downY = e.getY();
                animate().scaleX(0.88f).scaleY(0.88f).setDuration(90).start();
                return true;
            case MotionEvent.ACTION_UP:
                animate().scaleX(1f).scaleY(1f).setDuration(140).start();
                if (Math.abs(e.getX() - downX) < dp(12) && Math.abs(e.getY() - downY) < dp(12)) {
                    MoUi.haptic(this);
                    if (action != null) action.run();
                }
                return true;
            case MotionEvent.ACTION_CANCEL:
                animate().scaleX(1f).scaleY(1f).setDuration(140).start();
                return true;
        }
        return false;
    }

    private float dp(float v) {
        return v * getResources().getDisplayMetrics().density;
    }
}
