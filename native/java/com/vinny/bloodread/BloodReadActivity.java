package com.vinny.bloodread;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.pdf.PdfRenderer;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.text.Editable;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;
import org.bloodlang.ui.BloodView;

/**
 * Main Android Activity hosting BloodView, SAF (ACTION_OPEN_DOCUMENT_TREE) folder access,
 * and native page rendering for PDF (PdfRenderer) and CBZ/ZIP archives.
 */
public class BloodReadActivity extends Activity {
    public static final int REQ_OPEN_FOLDER = 200;

    // External event codes matched by bloodread_bridge.c (ui.android.EV_EXTERNAL = 265).
    public static final int EV_FOLDER_GRANTED = 1001;
    public static final int EV_FOLDER_CANCELLED = 1002;
    public static final int EV_VOL_NEXT = 1003;
    public static final int EV_VOL_PREV = 1004;
    public static final int EV_SEARCH_QUERY = 1005;
    public static final int EV_JUMP_PAGE = 1006;
    public static final int EV_PDF_RETRY_PW = 1007;

    private volatile boolean readerActive = false;
    private volatile boolean volumeKeysEnabled = true;

    private static final int BLOOD_VIEW_ID = 0x424C5244;
    private static final String PREFS_NAME = "bloodread_prefs";
    private static final String PROG_PREFIX = "page_";

    private BloodView bloodView;
    private LinearLayout searchBar;
    private EditText searchInput;
    private TextView searchClearBtn;

    // Active book session (PDF or CBZ/ZIP).
    private ParcelFileDescriptor activePfd;
    private PdfRenderer activePdf;
    private ZipFile activeZip;
    private File tempZipFile;
    private List<String> zipPageNames = new ArrayList<>();
    private int activePageCount = 0;
    private int lastPageW = 0;
    private int lastPageH = 0;
    private String pendingPdfPassword = null;
    private int activeMangaDir = -1; // -1=unspecified, 0=LTR, 1=RTL
    private int lastCoverW = 0;
    private int lastCoverH = 0;
    private static final int EPUB_MAX_IN_MEMORY_BYTES = 32 * 1024 * 1024;
    private static native int nativeParseEpub(
        byte[] data, List<String> outTitles, List<String> outTexts, String[] outMeta);
    private static native byte[] nativeExtractEpubCover(byte[] data);

    private List<String> epubPages = new ArrayList<>();
    private List<String> epubChapterTitles = new ArrayList<>();
    private List<Integer> epubChapterPages = new ArrayList<>();
    private List<String> activeEpubRawTitles = new ArrayList<>();
    private List<String> activeEpubRawTexts = new ArrayList<>();
    private int epubFontScale = 100; // 80..150
    private boolean activeIsEpub = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        System.loadLibrary("bloodread");

        bloodView = new BloodView(this);
        bloodView.setId(BLOOD_VIEW_ID);
        bloodView.setDarkStatusBarIcons(true);

        FrameLayout root = new FrameLayout(this);
        root.addView(bloodView, new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ));

        buildInlineSearchBar(root);
        setContentView(root);
    }

    private int dp(float value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void buildInlineSearchBar(FrameLayout root) {
        searchBar = new LinearLayout(this);
        searchBar.setOrientation(LinearLayout.HORIZONTAL);
        searchBar.setGravity(Gravity.CENTER_VERTICAL);
        searchBar.setPadding(dp(12), dp(4), dp(8), dp(4));
        searchBar.setVisibility(View.GONE);

        searchInput = new EditText(this);
        searchInput.setSingleLine(true);
        searchInput.setHint("Search titles...");
        searchInput.setTextSize(14f);
        searchInput.setBackground(null);
        searchInput.setPadding(dp(4), dp(6), dp(4), dp(6));
        searchInput.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void afterTextChanged(Editable s) {}
            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
                if (bloodView != null) {
                    String q = s != null ? s.toString() : "";
                    bloodView.postEvent(EV_SEARCH_QUERY, q.getBytes(StandardCharsets.UTF_8));
                }
            }
        });

        searchClearBtn = new TextView(this);
        searchClearBtn.setText("×");
        searchClearBtn.setTextSize(20f);
        searchClearBtn.setGravity(Gravity.CENTER);
        searchClearBtn.setPadding(dp(12), dp(4), dp(10), dp(4));
        searchClearBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                hideInlineSearch(true);
            }
        });

        searchBar.addView(searchInput, new LinearLayout.LayoutParams(
            0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f
        ));
        searchBar.addView(searchClearBtn, new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT
        ));

        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            dp(44)
        );
        lp.topMargin = dp(104);
        lp.leftMargin = dp(16);
        lp.rightMargin = dp(16);
        root.addView(searchBar, lp);
    }

    private void styleSearchBarForTheme(int themeMode) {
        int bgColor = (themeMode == 0) ? 0xFFF0EDE6 : ((themeMode == 1) ? 0xFF24272B : 0xFF141418);
        int fgColor = (themeMode == 0) ? 0xFF18181B : ((themeMode == 1) ? 0xFFF2F2F3 : 0xFFE8E8EA);
        int hintColor = (themeMode == 0) ? 0xFF8A8D93 : ((themeMode == 1) ? 0xFF6E7178 : 0xFF5E6166);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(bgColor);
        bg.setCornerRadius(dp(8));
        searchBar.setBackground(bg);
        searchInput.setTextColor(fgColor);
        searchInput.setHintTextColor(hintColor);
        searchClearBtn.setTextColor(hintColor);
    }

    private void hideInlineSearch(boolean clearQuery) {
        if (searchBar == null) return;
        searchBar.setVisibility(View.GONE);
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) {
            imm.hideSoftInputFromWindow(searchInput.getWindowToken(), 0);
        }
        if (clearQuery) {
            searchInput.setText("");
            if (bloodView != null) {
                bloodView.postEvent(EV_SEARCH_QUERY, new byte[0]);
            }
        }
    }

    @Override
    protected void onDestroy() {
        closeBook();
        super.onDestroy();
    }

    /** Launches Android's SAF folder picker without broad storage permissions. */
    public void openFolderPicker() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                intent.addFlags(
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION
                );
                startActivityForResult(intent, REQ_OPEN_FOLDER);
            }
        });
    }

    /** Lists direct children of folderUri (or tree root when empty) as TSV rows. */
    public String listTreeEntries(String treeUriStr, String folderUriStr) {
        if (treeUriStr == null || treeUriStr.isEmpty()) {
            return null;
        }
        Uri treeUri = Uri.parse(treeUriStr);
        String parentDocId = (folderUriStr == null || folderUriStr.isEmpty())
            ? DocumentsContract.getTreeDocumentId(treeUri)
            : DocumentsContract.getDocumentId(Uri.parse(folderUriStr));
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId);
        String[] projection = new String[] {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        };

        StringBuilder out = new StringBuilder();
        Cursor cursor = null;
        try {
            cursor = getContentResolver().query(childrenUri, projection, null, null, null);
            if (cursor == null) {
                return null;
            }
            while (cursor.moveToNext()) {
                String docId = cursor.getString(0);
                String name = sanitizeField(cursor.getString(1));
                String mime = sanitizeField(cursor.getString(2));
                long size = cursor.isNull(3) ? 0L : Math.max(0L, cursor.getLong(3));
                int isDir = DocumentsContract.Document.MIME_TYPE_DIR.equals(mime) ? 1 : 0;
                Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId);

                out.append(isDir)
                    .append('\t')
                    .append(size)
                    .append('\t')
                    .append(mime)
                    .append('\t')
                    .append(sanitizeField(docUri.toString()))
                    .append('\t')
                    .append(name)
                    .append('\n');
            }
            return out.toString();
        } catch (Exception e) {
            android.util.Log.e("BloodRead", "listTreeEntries failed", e);
            return null;
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
    }

    /**
     * Opens a PDF or CBZ/ZIP document from a granted SAF URI.
     * Returns page count (> 0) on success, or negative error code:
     *   -1 = invalid/corrupted, -2 = password-protected, -3 = unsupported format.
     */
    public int openBook(String docUriStr, String formatTag) {
        closeBook();
        runOnUiThread(new Runnable() {
            @Override public void run() { hideInlineSearch(false); }
        });
        if (docUriStr == null || docUriStr.isEmpty() || formatTag == null) {
            return -1;
        }
        Uri uri = Uri.parse(docUriStr);
        try {
            if ("PDF".equals(formatTag)) {
                ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                if (pfd == null) {
                    return -1;
                }
                activePfd = pfd;
                try {
                    if (pendingPdfPassword != null && !pendingPdfPassword.isEmpty()
                        && Build.VERSION.SDK_INT >= 35) {
                        android.graphics.pdf.LoadParams params = new android.graphics.pdf.LoadParams.Builder()
                            .setPassword(pendingPdfPassword)
                            .build();
                        activePdf = new PdfRenderer(activePfd, params);
                    } else {
                        activePdf = new PdfRenderer(activePfd);
                    }
                } catch (SecurityException se) {
                    pendingPdfPassword = null;
                    closeBook();
                    return -2;
                } finally {
                    pendingPdfPassword = null;
                }
                activePageCount = activePdf.getPageCount();
                readerActive = (activePageCount > 0);
                return activePageCount > 0 ? activePageCount : -1;
            }

            if ("CBZ".equals(formatTag)) {
                File tmp = File.createTempFile("bloodread_active_", ".cbz", getCacheDir());
                try (InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    if (in == null) {
                        tmp.delete();
                        return -1;
                    }
                    byte[] buf = new byte[16384];
                    int n;
                    while ((n = in.read(buf)) != -1) {
                        out.write(buf, 0, n);
                    }
                }
                tempZipFile = tmp;
                activeZip = new ZipFile(tmp);
                zipPageNames.clear();
                Enumeration<? extends ZipEntry> entries = activeZip.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry e = entries.nextElement();
                    if (!e.isDirectory() && isImageName(e.getName())) {
                        zipPageNames.add(e.getName());
                    }
                }
                Collections.sort(zipPageNames, String.CASE_INSENSITIVE_ORDER);
                parseComicInfoFromZip(activeZip);
                activePageCount = zipPageNames.size();
                readerActive = (activePageCount > 0);
                return activePageCount > 0 ? activePageCount : -1;
            }

            if ("EPUB".equals(formatTag)) {
                epubFontScale = Math.max(80, Math.min(150, loadPrefInt("epub_font_scale", 100)));
                byte[] epubBytes = readBytesCapped(uri, EPUB_MAX_IN_MEMORY_BYTES);
                if (epubBytes != null) {
                    List<String> titles = new ArrayList<>();
                    List<String> texts = new ArrayList<>();
                    String[] meta = new String[3];
                    int chCount = nativeParseEpub(epubBytes, titles, texts, meta);
                    if (chCount > 0 && !texts.isEmpty()) {
                        activeIsEpub = true;
                        activeEpubRawTitles = titles;
                        activeEpubRawTexts = texts;
                        epubPages = paginateChapters(
                            activeEpubRawTitles, activeEpubRawTexts, epubFontScale,
                            epubChapterTitles, epubChapterPages);
                        activePageCount = epubPages.size();
                        readerActive = (activePageCount > 0);
                        android.util.Log.i(
                            "BloodRead",
                            "epub opened via pkg/epub: title=" + (meta[0] != null ? meta[0] : "")
                                + " chapters=" + chCount + " pages=" + activePageCount);
                        return activePageCount > 0 ? activePageCount : -1;
                    }
                    android.util.Log.w(
                        "BloodRead",
                        "pkg/epub returned " + chCount + ", falling back to ZipFile");
                } else {
                    android.util.Log.i(
                        "BloodRead",
                        "EPUB exceeds 32 MiB cap, using ZipFile streaming fallback");
                }

                // Minimal ZipFile streaming fallback for EPUBs > 32 MiB (or quirky archives).
                File tmp = File.createTempFile("bloodread_active_", ".epub", getCacheDir());
                try (InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    if (in == null) {
                        tmp.delete();
                        return -1;
                    }
                    byte[] buf = new byte[16384];
                    int n;
                    while ((n = in.read(buf)) != -1) {
                        out.write(buf, 0, n);
                    }
                }
                tempZipFile = tmp;
                activeZip = new ZipFile(tmp);
                activeIsEpub = true;
                epubPages = extractEpubPages(activeZip, epubFontScale, epubChapterTitles, epubChapterPages);
                activePageCount = epubPages.size();
                readerActive = (activePageCount > 0);
                return activePageCount > 0 ? activePageCount : -1;
            }

            return -3;
        } catch (Exception e) {
            closeBook();
            return -1;
        }
    }

    /** Renders a 0-based page to tightly packed straight RGBA8 within maxW x maxH. */
    public byte[] renderBookPage(int pageIndex, int maxW, int maxH) {
        if (pageIndex < 0 || pageIndex >= activePageCount || maxW <= 0 || maxH <= 0) {
            return null;
        }
        try {
            Bitmap bmp = null;
            if (activePdf != null) {
                PdfRenderer.Page page = activePdf.openPage(pageIndex);
                try {
                    float scale = Math.min(
                        (float) maxW / Math.max(1, page.getWidth()),
                        (float) maxH / Math.max(1, page.getHeight())
                    );
                    int w = Math.max(1, Math.round(page.getWidth() * scale));
                    int h = Math.max(1, Math.round(page.getHeight() * scale));
                    bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                    Canvas canvas = new Canvas(bmp);
                    canvas.drawColor(Color.WHITE);
                    page.render(bmp, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY);
                } finally {
                    page.close();
                }
            } else if (activeIsEpub && pageIndex < epubPages.size()) {
                int w = 900;
                int h = 1600;
                int padX = Math.round(w * 0.08f);
                int padY = Math.round(h * 0.07f);
                int theme = loadPrefInt("theme_mode", 0);
                int bgColor = (theme == 0) ? 0xFFF7F5F0 : ((theme == 1) ? 0xFF121315 : 0xFF000000);
                int fgColor = (theme == 0) ? 0xFF18181B : ((theme == 1) ? 0xFFF2F2F3 : 0xFFE8E8EA);

                bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                Canvas canvas = new Canvas(bmp);
                canvas.drawColor(bgColor);

                TextPaint paint = new TextPaint(TextPaint.ANTI_ALIAS_FLAG);
                paint.setColor(fgColor);
                float baseSize = Math.max(24f, w * 0.044f);
                paint.setTextSize(baseSize * (epubFontScale / 100.0f));

                String pageText = epubPages.get(pageIndex);
                StaticLayout layout = StaticLayout.Builder
                    .obtain(pageText, 0, pageText.length(), paint, w - padX * 2)
                    .setAlignment(Layout.Alignment.ALIGN_NORMAL)
                    .setLineSpacing(6f, 1.28f)
                    .build();
                canvas.save();
                canvas.translate(padX, padY);
                layout.draw(canvas);
                canvas.restore();
            } else if (activeZip != null) {
                ZipEntry entry = activeZip.getEntry(zipPageNames.get(pageIndex));
                if (entry == null) {
                    return null;
                }
                byte[] raw;
                try (InputStream in = activeZip.getInputStream(entry)) {
                    raw = readAllBytes(in);
                }
                BitmapFactory.Options bounds = new BitmapFactory.Options();
                bounds.inJustDecodeBounds = true;
                BitmapFactory.decodeByteArray(raw, 0, raw.length, bounds);

                int sample = 1;
                while ((bounds.outWidth / sample) > maxW * 2 || (bounds.outHeight / sample) > maxH * 2) {
                    sample *= 2;
                }
                BitmapFactory.Options opts = new BitmapFactory.Options();
                opts.inSampleSize = sample;
                opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                Bitmap decoded = BitmapFactory.decodeByteArray(raw, 0, raw.length, opts);
                if (decoded == null) {
                    return null;
                }
                float scale = Math.min(
                    (float) maxW / Math.max(1, decoded.getWidth()),
                    (float) maxH / Math.max(1, decoded.getHeight())
                );
                if (scale < 1.0f) {
                    int w = Math.max(1, Math.round(decoded.getWidth() * scale));
                    int h = Math.max(1, Math.round(decoded.getHeight() * scale));
                    bmp = Bitmap.createScaledBitmap(decoded, w, h, true);
                    if (bmp != decoded) {
                        decoded.recycle();
                    }
                } else {
                    bmp = decoded;
                }
            }

            if (bmp == null) {
                return null;
            }
            lastPageW = bmp.getWidth();
            lastPageH = bmp.getHeight();
            ByteBuffer bb = ByteBuffer.allocate(bmp.getByteCount());
            bmp.copyPixelsToBuffer(bb);
            bmp.recycle();
            return bb.array();
        } catch (Exception e) {
            android.util.Log.e("BloodRead", "renderBookPage failed for page " + pageIndex, e);
            return null;
        }
    }

    public int getLastPageWidth() {
        return lastPageW;
    }

    public int repaginateEpub(int newScalePct, int currentPage) {
        if (!activeIsEpub) return activePageCount;
        if (activeEpubRawTexts.isEmpty() && activeZip == null) return activePageCount;
        int clamped = Math.max(80, Math.min(150, newScalePct));
        epubFontScale = clamped;
        savePrefInt("epub_font_scale", clamped);
        int oldTotal = Math.max(1, epubPages.size());
        float frac = (float) Math.max(0, currentPage) / (float) oldTotal;
        if (!activeEpubRawTexts.isEmpty()) {
            epubPages = paginateChapters(
                activeEpubRawTitles, activeEpubRawTexts, epubFontScale,
                epubChapterTitles, epubChapterPages);
        } else {
            epubPages = extractEpubPages(activeZip, epubFontScale, epubChapterTitles, epubChapterPages);
        }
        activePageCount = epubPages.size();
        int mapped = Math.round(frac * Math.max(0, activePageCount - 1));
        return Math.max(0, Math.min(Math.max(0, activePageCount - 1), mapped));
    }

    public int getActivePageCount() {
        return activePageCount;
    }

    public void openPdfPasswordDialog(final String uri, final String name) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                final EditText input = new EditText(BloodReadActivity.this);
                input.setSingleLine(true);
                input.setHint("PDF password");
                input.setInputType(
                    android.text.InputType.TYPE_CLASS_TEXT
                        | android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
                );
                new android.app.AlertDialog.Builder(BloodReadActivity.this)
                    .setTitle("Protected PDF")
                    .setMessage(name)
                    .setView(input)
                    .setPositiveButton("Unlock", new android.content.DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(android.content.DialogInterface dialog, int which) {
                            pendingPdfPassword = input.getText() != null ? input.getText().toString() : "";
                            if (bloodView != null) {
                                String payload = uri + "\t" + name + "\tPDF";
                                bloodView.postEvent(EV_PDF_RETRY_PW, payload.getBytes(StandardCharsets.UTF_8));
                            }
                        }
                    })
                    .setNegativeButton("Cancel", null)
                    .show();
            }
        });
    }

    public void openPdfSearchDialog(final int currentPage) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (activePdf == null) return;
                final EditText input = new EditText(BloodReadActivity.this);
                input.setSingleLine(true);
                input.setHint("Find text in PDF...");
                new android.app.AlertDialog.Builder(BloodReadActivity.this)
                    .setTitle("Search PDF")
                    .setView(input)
                    .setPositiveButton("Find", new android.content.DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(android.content.DialogInterface dialog, int which) {
                            String q = input.getText() != null ? input.getText().toString().trim() : "";
                            if (q.isEmpty() || activePdf == null || Build.VERSION.SDK_INT < 35) return;
                            int total = activePdf.getPageCount();
                            for (int step = 1; step <= total; step++) {
                                int idx = (currentPage + step) % total;
                                PdfRenderer.Page pg = activePdf.openPage(idx);
                                try {
                                    List<android.graphics.pdf.models.PageMatchBounds> matches = pg.searchText(q);
                                    if (matches != null && !matches.isEmpty()) {
                                        if (bloodView != null) {
                                            bloodView.postEvent(
                                                EV_JUMP_PAGE,
                                                String.valueOf(idx).getBytes(StandardCharsets.UTF_8)
                                            );
                                        }
                                        return;
                                    }
                                } finally {
                                    pg.close();
                                }
                            }
                        }
                    })
                    .setNegativeButton("Cancel", null)
                    .show();
            }
        });
    }

    public void openChapterPicker() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (epubChapterTitles.isEmpty()) return;
                final String[] items = epubChapterTitles.toArray(new String[0]);
                new android.app.AlertDialog.Builder(BloodReadActivity.this)
                    .setTitle("Chapters")
                    .setItems(items, new android.content.DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(android.content.DialogInterface dialog, int which) {
                            if (which >= 0 && which < epubChapterPages.size() && bloodView != null) {
                                int p = epubChapterPages.get(which);
                                String payload = String.valueOf(p);
                                bloodView.postEvent(EV_JUMP_PAGE, payload.getBytes(StandardCharsets.UTF_8));
                            }
                        }
                    })
                    .show();
            }
        });
    }

    public byte[] buildBrandLogo() {
        final int s = 128;
        Bitmap bmp = Bitmap.createBitmap(s, s, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        c.drawColor(Color.TRANSPARENT);

        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(Color.WHITE);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(s * 0.085f);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setStrokeJoin(Paint.Join.ROUND);

        Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        fill.setColor(Color.WHITE);
        fill.setStyle(Paint.Style.FILL);

        float cx = s * 0.5f;
        float topY = s * 0.18f;
        float botY = s * 0.84f;
        float outer = s * 0.40f;
        float dip = s * 0.08f;

        Path left = new Path();
        left.moveTo(cx, topY + dip);
        left.lineTo(cx - outer, topY);
        left.lineTo(cx - outer, botY - dip);
        left.lineTo(cx, botY);
        left.close();
        c.drawPath(left, p);

        Path right = new Path();
        right.moveTo(cx, topY + dip);
        right.lineTo(cx + outer, topY);
        right.lineTo(cx + outer, botY - dip);
        right.lineTo(cx, botY);
        right.close();
        c.drawPath(right, p);

        // Ribbon bookmark
        float bmW = s * 0.13f;
        float bmX = cx + s * 0.11f;
        float bmTop = topY + dip * 0.4f;
        float bmBot = s * 0.62f;
        Path bm = new Path();
        bm.moveTo(bmX, bmTop);
        bm.lineTo(bmX + bmW, bmTop);
        bm.lineTo(bmX + bmW, bmBot);
        bm.lineTo(bmX + bmW * 0.5f, bmBot - bmW * 0.45f);
        bm.lineTo(bmX, bmBot);
        bm.close();
        c.drawPath(bm, fill);

        ByteBuffer bb = ByteBuffer.allocate(bmp.getByteCount());
        bmp.copyPixelsToBuffer(bb);
        bmp.recycle();
        return bb.array();
    }

    public int getLastPageHeight() {
        return lastPageH;
    }

    /** Returns -1 if ComicInfo.xml did not specify direction, 0 for LTR, 1 for RTL. */
    public int getActiveMangaDirection() {
        return activeMangaDir;
    }

    public int getLastCoverWidth() {
        return lastCoverW;
    }

    public int getLastCoverHeight() {
        return lastCoverH;
    }

    /** Extracts a small RGBA8 cover thumbnail (first page) for the Library grid. */
    public byte[] extractCoverThumbnail(String docUriStr, String formatTag, int maxW, int maxH) {
        lastCoverW = 0;
        lastCoverH = 0;
        if (docUriStr == null || docUriStr.isEmpty() || formatTag == null) return null;
        Uri uri = Uri.parse(docUriStr);
        Bitmap bmp = null;
        try {
            if ("PDF".equals(formatTag)) {
                ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                if (pfd == null) return null;
                PdfRenderer pdf = null;
                try {
                    pdf = new PdfRenderer(pfd);
                    if (pdf.getPageCount() <= 0) return null;
                    PdfRenderer.Page page = pdf.openPage(0);
                    try {
                        float scale = Math.min(
                            (float) maxW / Math.max(1, page.getWidth()),
                            (float) maxH / Math.max(1, page.getHeight())
                        );
                        int w = Math.max(1, Math.round(page.getWidth() * scale));
                        int h = Math.max(1, Math.round(page.getHeight() * scale));
                        bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                        Canvas c = new Canvas(bmp);
                        c.drawColor(Color.WHITE);
                        page.render(bmp, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY);
                    } finally {
                        page.close();
                    }
                } finally {
                    if (pdf != null) try { pdf.close(); } catch (Exception ignored) {}
                    try { pfd.close(); } catch (Exception ignored) {}
                }
            } else if ("EPUB".equals(formatTag)) {
                byte[] epubBytes = readBytesCapped(uri, EPUB_MAX_IN_MEMORY_BYTES);
                if (epubBytes != null) {
                    byte[] coverBytes = nativeExtractEpubCover(epubBytes);
                    if (coverBytes != null && coverBytes.length > 0) {
                        BitmapFactory.Options bopts = new BitmapFactory.Options();
                        bopts.inJustDecodeBounds = true;
                        BitmapFactory.decodeByteArray(coverBytes, 0, coverBytes.length, bopts);
                        int sample = 1;
                        while ((bopts.outWidth / sample) > maxW * 2 || (bopts.outHeight / sample) > maxH * 2) {
                            sample *= 2;
                        }
                        BitmapFactory.Options dopts = new BitmapFactory.Options();
                        dopts.inSampleSize = sample;
                        dopts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                        Bitmap decoded = BitmapFactory.decodeByteArray(coverBytes, 0, coverBytes.length, dopts);
                        if (decoded != null) {
                            float scale = Math.min(
                                (float) maxW / Math.max(1, decoded.getWidth()),
                                (float) maxH / Math.max(1, decoded.getHeight())
                            );
                            if (scale < 1.0f) {
                                int w = Math.max(1, Math.round(decoded.getWidth() * scale));
                                int h = Math.max(1, Math.round(decoded.getHeight() * scale));
                                bmp = Bitmap.createScaledBitmap(decoded, w, h, true);
                                if (bmp != decoded) decoded.recycle();
                            } else {
                                bmp = decoded;
                            }
                        }
                    }
                }
            } else if ("CBZ".equals(formatTag)) {
                try (InputStream rawIn = getContentResolver().openInputStream(uri);
                     ZipInputStream zin = new ZipInputStream(rawIn)) {
                    ZipEntry e;
                    String bestName = null;
                    byte[] bestBytes = null;
                    int scanned = 0;
                    while ((e = zin.getNextEntry()) != null && scanned < 12) {
                        if (!e.isDirectory() && isImageName(e.getName())) {
                            scanned++;
                            if (bestName == null || e.getName().compareToIgnoreCase(bestName) < 0) {
                                bestName = e.getName();
                                bestBytes = readAllBytes(zin);
                            }
                        }
                    }
                    if (bestBytes != null && bestBytes.length > 0) {
                        BitmapFactory.Options bopts = new BitmapFactory.Options();
                        bopts.inJustDecodeBounds = true;
                        BitmapFactory.decodeByteArray(bestBytes, 0, bestBytes.length, bopts);
                        int sample = 1;
                        while ((bopts.outWidth / sample) > maxW * 2 || (bopts.outHeight / sample) > maxH * 2) {
                            sample *= 2;
                        }
                        BitmapFactory.Options dopts = new BitmapFactory.Options();
                        dopts.inSampleSize = sample;
                        dopts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                        Bitmap decoded = BitmapFactory.decodeByteArray(bestBytes, 0, bestBytes.length, dopts);
                        if (decoded != null) {
                            float scale = Math.min(
                                (float) maxW / Math.max(1, decoded.getWidth()),
                                (float) maxH / Math.max(1, decoded.getHeight())
                            );
                            if (scale < 1.0f) {
                                int w = Math.max(1, Math.round(decoded.getWidth() * scale));
                                int h = Math.max(1, Math.round(decoded.getHeight() * scale));
                                bmp = Bitmap.createScaledBitmap(decoded, w, h, true);
                                if (bmp != decoded) decoded.recycle();
                            } else {
                                bmp = decoded;
                            }
                        }
                    }
                }
            }
            if (bmp == null) return null;
            lastCoverW = bmp.getWidth();
            lastCoverH = bmp.getHeight();
            ByteBuffer bb = ByteBuffer.allocate(bmp.getByteCount());
            bmp.copyPixelsToBuffer(bb);
            bmp.recycle();
            return bb.array();
        } catch (Exception e) {
            if (bmp != null) bmp.recycle();
            return null;
        }
    }

    private void parseComicInfoFromZip(ZipFile zip) {
        activeMangaDir = -1;
        try {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry e = entries.nextElement();
                String lower = e.getName().toLowerCase(Locale.US);
                if (lower.equals("comicinfo.xml") || lower.endsWith("/comicinfo.xml")) {
                    try (InputStream in = zip.getInputStream(e)) {
                        String xml = new String(readAllBytes(in), StandardCharsets.UTF_8);
                        if (xml.contains("<Manga>YesAndRightToLeft</Manga>") || xml.contains("<Manga>Yes</Manga>")) {
                            activeMangaDir = 1;
                        } else if (xml.contains("<Manga>No</Manga>")) {
                            activeMangaDir = 0;
                        }
                    }
                    break;
                }
            }
        } catch (Exception ignored) {}
    }

    public void openSearchDialog(final String initialQuery) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (searchBar == null) return;
                if (searchBar.getVisibility() == View.VISIBLE) {
                    hideInlineSearch(false);
                    return;
                }
                styleSearchBarForTheme(loadPrefInt("theme_mode", 0));
                searchBar.setVisibility(View.VISIBLE);
                searchInput.requestFocus();
                InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null) {
                    imm.showSoftInput(searchInput, InputMethodManager.SHOW_IMPLICIT);
                }
            }
        });
    }

    public void setVolumeKeysEnabled(boolean enabled) {
        this.volumeKeysEnabled = enabled;
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (readerActive && volumeKeysEnabled && bloodView != null) {
            if (keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
                bloodView.postEvent(EV_VOL_NEXT, null);
                return true;
            }
            if (keyCode == KeyEvent.KEYCODE_VOLUME_UP) {
                bloodView.postEvent(EV_VOL_PREV, null);
                return true;
            }
        }
        return super.onKeyDown(keyCode, event);
    }

    public void setImmersiveFullscreen(final boolean enabled) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    WindowInsetsController ctl = getWindow().getInsetsController();
                    if (ctl != null) {
                        if (enabled) {
                            ctl.setSystemBarsBehavior(
                                WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                            );
                            ctl.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                        } else {
                            ctl.show(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                        }
                    }
                } else {
                    View decor = getWindow().getDecorView();
                    if (enabled) {
                        decor.setSystemUiVisibility(
                            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                                | View.SYSTEM_UI_FLAG_FULLSCREEN
                                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        );
                    } else {
                        decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_VISIBLE);
                    }
                }
            }
        });
    }

    public void setKeepScreenOn(final boolean keepOn) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (keepOn) {
                    getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                } else {
                    getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                }
            }
        });
    }

    public void clearTempCache() {
        try {
            File dir = getCacheDir();
            if (dir == null) return;
            File[] files = dir.listFiles();
            if (files == null) return;
            for (File f : files) {
                if (tempZipFile != null && f.equals(tempZipFile)) continue;
                if (f.isFile()) {
                    f.delete();
                }
            }
        } catch (Exception ignored) {}
    }

    public void savePrefInt(String key, int value) {
        if (key == null) return;
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        prefs.edit().putInt(key, value).apply();
    }

    public int loadPrefInt(String key, int defaultValue) {
        if (key == null) return defaultValue;
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        return prefs.getInt(key, defaultValue);
    }

    public void savePrefString(String key, String value) {
        if (key == null) return;
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (value == null) {
            prefs.edit().remove(key).apply();
        } else {
            prefs.edit().putString(key, value).apply();
        }
    }

    public String loadPrefString(String key) {
        if (key == null) return "";
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String v = prefs.getString(key, "");
        return v != null ? v : "";
    }

    public void saveBookProgress(String uri, String name, String fmt, int page, int total) {
        if (uri == null || uri.isEmpty()) return;
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        prefs.edit()
            .putInt(PROG_PREFIX + uri, Math.max(0, page))
            .putString("last_book_uri", uri)
            .putString("last_book_name", sanitizeField(name))
            .putString("last_book_fmt", sanitizeField(fmt))
            .putInt("last_book_page", Math.max(0, page))
            .putInt("last_book_total", Math.max(0, total))
            .apply();
    }

    public int loadBookPage(String uri) {
        if (uri == null || uri.isEmpty()) return 0;
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        return Math.max(0, prefs.getInt(PROG_PREFIX + uri, 0));
    }

    public String loadLastBook() {
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String uri = prefs.getString("last_book_uri", "");
        if (uri == null || uri.isEmpty()) return "";
        String name = sanitizeField(prefs.getString("last_book_name", ""));
        String fmt = sanitizeField(prefs.getString("last_book_fmt", ""));
        int page = Math.max(0, prefs.getInt("last_book_page", 0));
        int total = Math.max(0, prefs.getInt("last_book_total", 0));
        return uri + "\t" + name + "\t" + fmt + "\t" + page + "\t" + total;
    }

    public void closeBook() {
        readerActive = false;
        activePageCount = 0;
        lastPageW = 0;
        lastPageH = 0;
        activeIsEpub = false;
        activeMangaDir = -1;
        epubPages.clear();
        epubChapterTitles.clear();
        epubChapterPages.clear();
        activeEpubRawTitles.clear();
        activeEpubRawTexts.clear();
        zipPageNames.clear();
        if (activePdf != null) {
            try { activePdf.close(); } catch (Exception ignored) {}
            activePdf = null;
        }
        if (activePfd != null) {
            try { activePfd.close(); } catch (Exception ignored) {}
            activePfd = null;
        }
        if (activeZip != null) {
            try { activeZip.close(); } catch (Exception ignored) {}
            activeZip = null;
        }
        if (tempZipFile != null) {
            try { tempZipFile.delete(); } catch (Exception ignored) {}
            tempZipFile = null;
        }
    }

    /** Reads up to maxBytes from a SAF URI; returns null if the stream exceeds maxBytes. */
    private byte[] readBytesCapped(Uri uri, int maxBytes) {
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) return null;
            java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            int total = 0;
            int n;
            while ((n = in.read(buf)) != -1) {
                total += n;
                if (total > maxBytes) return null;
                bos.write(buf, 0, n);
            }
            return bos.toByteArray();
        } catch (Exception e) {
            return null;
        }
    }

    /** Paginates Blood-parsed EPUB chapters using exact StaticLayout line heights. */
    private static List<String> paginateChapters(
        List<String> titles,
        List<String> plainTexts,
        int fontScalePct,
        List<String> outChapterTitles,
        List<Integer> outChapterPages
    ) {
        List<String> pages = new ArrayList<>();
        outChapterTitles.clear();
        outChapterPages.clear();
        final int pageW = 900;
        final int pageH = 1600;
        final int padX = Math.round(pageW * 0.08f);
        final int padY = Math.round(pageH * 0.07f);
        final int contentW = pageW - padX * 2;
        final int contentH = pageH - padY * 2;

        TextPaint measurePaint = new TextPaint(TextPaint.ANTI_ALIAS_FLAG);
        float baseSize = Math.max(24f, pageW * 0.044f);
        measurePaint.setTextSize(baseSize * (fontScalePct / 100.0f));

        for (int i = 0; i < plainTexts.size(); i++) {
            String text = plainTexts.get(i);
            if (text == null || text.isEmpty()) continue;
            String chTitle = (i < titles.size() && titles.get(i) != null && !titles.get(i).isEmpty())
                ? titles.get(i)
                : ("Chapter " + (i + 1));
            outChapterTitles.add(chTitle);
            outChapterPages.add(pages.size());

            StaticLayout layout = StaticLayout.Builder
                .obtain(text, 0, text.length(), measurePaint, contentW)
                .setAlignment(Layout.Alignment.ALIGN_NORMAL)
                .setLineSpacing(6f, 1.28f)
                .build();

            int lineCount = layout.getLineCount();
            int firstLine = 0;
            while (firstLine < lineCount) {
                int pageTopY = layout.getLineTop(firstLine);
                int lastLine = firstLine;
                while (lastLine + 1 < lineCount
                    && (layout.getLineBottom(lastLine + 1) - pageTopY) <= contentH) {
                    lastLine++;
                }
                int startIdx = layout.getLineStart(firstLine);
                int endIdx = layout.getLineEnd(lastLine);
                String chunk = text.substring(startIdx, endIdx).trim();
                if (!chunk.isEmpty()) pages.add(chunk);
                firstLine = lastLine + 1;
            }
        }
        return pages;
    }

    private static List<String> extractEpubPages(
        ZipFile zip,
        int fontScalePct,
        List<String> outChapterTitles,
        List<Integer> outChapterPages
    ) {
        List<String> pages = new ArrayList<>();
        outChapterTitles.clear();
        outChapterPages.clear();
        try {
            // Collect spine-ordered XHTML/HTML entries (fallback to alphabetical if OPF missing).
            List<String> chapterPaths = new ArrayList<>();
            ZipEntry container = zip.getEntry("META-INF/container.xml");
            if (container != null) {
                String cxml = new String(readAllBytes(zip.getInputStream(container)), StandardCharsets.UTF_8);
                String opfPath = findAttr(cxml, "full-path");
                if (opfPath != null && !opfPath.isEmpty()) {
                    String baseDir = "";
                    int slash = opfPath.lastIndexOf('/');
                    if (slash >= 0) baseDir = opfPath.substring(0, slash + 1);
                    ZipEntry opfEntry = zip.getEntry(opfPath);
                    if (opfEntry != null) {
                        String opf = new String(readAllBytes(zip.getInputStream(opfEntry)), StandardCharsets.UTF_8);
                        java.util.Map<String, String> manifest = new java.util.HashMap<>();
                        int idx = 0;
                        while ((idx = opf.indexOf("<item ", idx)) >= 0) {
                            int end = opf.indexOf('>', idx);
                            if (end < 0) break;
                            String tag = opf.substring(idx, end + 1);
                            String id = findAttr(tag, "id");
                            String href = findAttr(tag, "href");
                            if (id != null && href != null) {
                                manifest.put(id, baseDir + href);
                            }
                            idx = end + 1;
                        }
                        idx = 0;
                        while ((idx = opf.indexOf("<itemref ", idx)) >= 0) {
                            int end = opf.indexOf('>', idx);
                            if (end < 0) break;
                            String tag = opf.substring(idx, end + 1);
                            String idref = findAttr(tag, "idref");
                            String path = (idref != null) ? manifest.get(idref) : null;
                            if (path != null && zip.getEntry(path) != null) {
                                chapterPaths.add(path);
                            }
                            idx = end + 1;
                        }
                    }
                }
            }
            if (chapterPaths.isEmpty()) {
                Enumeration<? extends ZipEntry> entries = zip.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry e = entries.nextElement();
                    String low = e.getName().toLowerCase(Locale.US);
                    if (!e.isDirectory() && (low.endsWith(".xhtml") || low.endsWith(".html") || low.endsWith(".htm"))) {
                        chapterPaths.add(e.getName());
                    }
                }
                Collections.sort(chapterPaths, String.CASE_INSENSITIVE_ORDER);
            }

            // Paginate each chapter by real StaticLayout line heights so zero lines are ever cut off.
            final int pageW = 900;
            final int pageH = 1600;
            final int padX = Math.round(pageW * 0.08f);
            final int padY = Math.round(pageH * 0.07f);
            final int contentW = pageW - padX * 2;
            final int contentH = pageH - padY * 2;

            TextPaint measurePaint = new TextPaint(TextPaint.ANTI_ALIAS_FLAG);
            float baseSize = Math.max(24f, pageW * 0.044f);
            measurePaint.setTextSize(baseSize * (fontScalePct / 100.0f));

            int chapNum = 0;
            for (String path : chapterPaths) {
                ZipEntry e = zip.getEntry(path);
                if (e == null) continue;
                String html = new String(readAllBytes(zip.getInputStream(e)), StandardCharsets.UTF_8);
                String text = stripHtmlToText(html);
                if (text.isEmpty()) continue;

                chapNum++;
                String chTitle = extractChapterTitle(html, text, chapNum);
                outChapterTitles.add(chTitle);
                outChapterPages.add(pages.size());

                StaticLayout layout = StaticLayout.Builder
                    .obtain(text, 0, text.length(), measurePaint, contentW)
                    .setAlignment(Layout.Alignment.ALIGN_NORMAL)
                    .setLineSpacing(6f, 1.28f)
                    .build();

                int lineCount = layout.getLineCount();
                int firstLine = 0;
                while (firstLine < lineCount) {
                    int pageTopY = layout.getLineTop(firstLine);
                    int lastLine = firstLine;
                    while (lastLine + 1 < lineCount
                        && (layout.getLineBottom(lastLine + 1) - pageTopY) <= contentH) {
                        lastLine++;
                    }
                    int startIdx = layout.getLineStart(firstLine);
                    int endIdx = layout.getLineEnd(lastLine);
                    String chunk = text.substring(startIdx, endIdx).trim();
                    if (!chunk.isEmpty()) pages.add(chunk);
                    firstLine = lastLine + 1;
                }
            }
        } catch (Exception e) {
            android.util.Log.e("BloodRead", "EPUB parse failed", e);
        }
        return pages;
    }

    private static String extractChapterTitle(String html, String plainText, int fallbackNum) {
        java.util.regex.Matcher m = java.util.regex.Pattern
            .compile("(?is)<(h1|h2|title)[^>]*>(.*?)</\\1>")
            .matcher(html);
        if (m.find()) {
            String raw = stripHtmlToText(m.group(2)).replace('\n', ' ').trim();
            if (!raw.isEmpty() && raw.length() <= 60) {
                return raw;
            }
        }
        String firstLine = plainText.split("\\n")[0].trim();
        if (!firstLine.isEmpty()) {
            return firstLine.length() > 48 ? firstLine.substring(0, 48) + "..." : firstLine;
        }
        return "Chapter " + fallbackNum;
    }

    private static String findAttr(String xml, String name) {
        String key = name + "=\"";
        int i = xml.indexOf(key);
        if (i < 0) return null;
        i += key.length();
        int j = xml.indexOf('"', i);
        return (j > i) ? xml.substring(i, j) : null;
    }

    private static String stripHtmlToText(String html) {
        // Remove <script>, <style>, and <head> blocks.
        String s = html
            .replaceAll("(?is)<head[^>]*>.*?</head>", "")
            .replaceAll("(?is)<script[^>]*>.*?</script>", "")
            .replaceAll("(?is)<style[^>]*>.*?</style>", "")
            .replaceAll("(?i)<br\\s*/?>", "\n")
            .replaceAll("(?i)</(p|div|h1|h2|h3|h4|h5|h6|li|blockquote)>", "\n\n")
            .replaceAll("<[^>]+>", "");
        s = s.replace("&nbsp;", " ")
            .replace("&amp;", "&")
            .replace("&lt;", "<")
            .replace("&gt;", ">")
            .replace("&quot;", "\"")
            .replace("&#39;", "'")
            .replace("&apos;", "'");
        return s.replaceAll("[ \\t\\r]+", " ").replaceAll("\\n{3,}", "\n\n").trim();
    }

    private static byte[] readAllBytes(InputStream in) throws Exception {
        java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        int n;
        while ((n = in.read(buf)) != -1) {
            bos.write(buf, 0, n);
        }
        return bos.toByteArray();
    }

    private static boolean isImageName(String name) {
        String lower = name.toLowerCase(Locale.US);
        return lower.endsWith(".jpg")
            || lower.endsWith(".jpeg")
            || lower.endsWith(".png")
            || lower.endsWith(".webp")
            || lower.endsWith(".gif")
            || lower.endsWith(".bmp");
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_OPEN_FOLDER || bloodView == null) {
            return;
        }
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) {
            bloodView.postEvent(EV_FOLDER_CANCELLED, null);
            return;
        }
        Uri treeUri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(
                treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION
            );
        } catch (SecurityException ignored) {
            // Some document providers do not grant persistable permissions.
        }
        byte[] payload = treeUri.toString().getBytes(StandardCharsets.UTF_8);
        bloodView.postEvent(EV_FOLDER_GRANTED, payload);
    }

    private static String sanitizeField(String value) {
        if (value == null) {
            return "";
        }
        return value.replace('\t', ' ').replace('\r', ' ').replace('\n', ' ');
    }
}
