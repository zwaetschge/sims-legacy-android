package ch.plum.simsrecomp;

import android.content.Context;

/** Compact localization helper so all user-facing strings resolve from strings.xml (EN/DE). */
final class S {
    private static volatile Context appCtx;

    static void init(Context ctx) {
        if (ctx != null) appCtx = ctx.getApplicationContext();
    }

    static String t(int resId, Object... args) {
        Context c = appCtx;
        if (c == null) return "";
        return args.length == 0 ? c.getString(resId) : c.getString(resId, args);
    }
}
