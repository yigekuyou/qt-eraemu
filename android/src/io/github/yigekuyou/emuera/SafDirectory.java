package io.github.yigekuyou.emuera;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.util.Log;

import java.util.ArrayList;

/** A single provider query supplies all metadata needed by the directory snapshot. */
public final class SafDirectory {
    private SafDirectory() {}

    // Flat triples: display name, original document URI, directory flag.
    // null means unsupported/failed; an empty array means a successful empty listing.
    public static String[] list(Context context, String path) {
        try {
            Uri parent = Uri.parse(path);
            if (!DocumentsContract.isTreeUri(parent))
                return null;
            String parentId = DocumentsContract.isDocumentUri(context, parent)
                    ? DocumentsContract.getDocumentId(parent)
                    : DocumentsContract.getTreeDocumentId(parent);
            Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(parent, parentId);
            String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
                                Document.COLUMN_MIME_TYPE};
            ArrayList<String> result = new ArrayList<>();
            try (Cursor cursor = context.getContentResolver().query(
                    children, columns, null, null, null)) {
                if (cursor == null)
                    return null;
                while (cursor.moveToNext()) {
                    String id = cursor.getString(0);
                    String name = cursor.getString(1);
                    String mime = cursor.getString(2);
                    if (id == null || name == null || mime == null)
                        return null;
                    result.add(name);
                    // Document IDs are opaque: never append display names to form a URI.
                    result.add(DocumentsContract.buildDocumentUriUsingTree(parent, id).toString());
                    result.add(Document.MIME_TYPE_DIR.equals(mime) ? "1" : "0");
                }
                // Cloud providers can return an incomplete listing while loading.
                if (cursor.getExtras().getBoolean(DocumentsContract.EXTRA_LOADING, false))
                    return null;
            }
            return result.toArray(new String[0]);
        } catch (RuntimeException exception) {
            Log.w("Emuera", "SAF batch listing failed; falling back to Qt", exception);
            return null;
        }
    }
}
