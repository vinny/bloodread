package com.vinny.bloodread;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import java.nio.charset.StandardCharsets;
import org.bloodlang.ui.BloodView;

/**
 * Main Android Activity hosting BloodView and forwarding Storage Access Framework
 * (ACTION_OPEN_DOCUMENT_TREE) folder grants and directory listings into Blood.
 */
public class BloodReadActivity extends Activity {
    public static final int REQ_OPEN_FOLDER = 200;

    // External event codes matched by src/main.blood (ui.android.EV_EXTERNAL).
    public static final int EV_FOLDER_GRANTED = 1001;
    public static final int EV_FOLDER_CANCELLED = 1002;

    private static final int BLOOD_VIEW_ID = 0x424C5244;

    private BloodView bloodView;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        System.loadLibrary("bloodread");

        bloodView = new BloodView(this);
        bloodView.setId(BLOOD_VIEW_ID);
        bloodView.setDarkStatusBarIcons(true);
        setContentView(bloodView);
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
            return null;
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
    }

    /** Opens a read-only file descriptor for a document URI inside a granted SAF tree. */
    public int openTreeDocument(String docUriStr) {
        if (docUriStr == null || docUriStr.isEmpty()) {
            return -1;
        }
        try {
            ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(Uri.parse(docUriStr), "r");
            if (pfd == null) {
                return -1;
            }
            return pfd.detachFd();
        } catch (Exception e) {
            return -1;
        }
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
