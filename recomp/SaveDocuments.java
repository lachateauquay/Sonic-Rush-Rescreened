package org.rescreened.rush;

import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;

import java.io.File;
import java.io.FileNotFoundException;

/** The cartridge save is copyable from Files. This provider exposes one file. */
public final class SaveDocuments extends DocumentsProvider {
    private static final String ROOT = "saves";
    private static final String SAVE = "rush.sav";
    private static final String MIME = "application/octet-stream";
    private static final String[] ROOT_COLUMNS = {Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID,
        Root.COLUMN_TITLE, Root.COLUMN_FLAGS, Root.COLUMN_ICON, Root.COLUMN_MIME_TYPES};
    private static final String[] DOC_COLUMNS = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_MIME_TYPE, Document.COLUMN_FLAGS, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED};

    @Override public boolean onCreate() { return true; }

    private File save() { return new File(getContext().getFilesDir(),SAVE); }

    @Override public Cursor queryRoots(String[] projection) {
        MatrixCursor rows=new MatrixCursor(projection!=null?projection:ROOT_COLUMNS);
        rows.newRow().add(Root.COLUMN_ROOT_ID,ROOT).add(Root.COLUMN_DOCUMENT_ID,ROOT)
            .add(Root.COLUMN_TITLE,getContext().getApplicationInfo().loadLabel(getContext().getPackageManager()))
            .add(Root.COLUMN_FLAGS,Root.FLAG_LOCAL_ONLY|Root.FLAG_SUPPORTS_IS_CHILD)
            .add(Root.COLUMN_ICON,getContext().getApplicationInfo().icon).add(Root.COLUMN_MIME_TYPES,MIME);
        return rows;
    }

    private void addDocument(MatrixCursor rows,String id) throws FileNotFoundException {
        boolean directory=ROOT.equals(id);
        File save=save();
        if(!directory && (!SAVE.equals(id) || !save.isFile())) throw new FileNotFoundException(id);
        rows.newRow().add(Document.COLUMN_DOCUMENT_ID,id)
            .add(Document.COLUMN_DISPLAY_NAME,directory?"Cartridge save":SAVE)
            .add(Document.COLUMN_MIME_TYPE,directory?Document.MIME_TYPE_DIR:MIME)
            .add(Document.COLUMN_FLAGS,0)
            .add(Document.COLUMN_SIZE,directory?null:save.length())
            .add(Document.COLUMN_LAST_MODIFIED,directory?null:save.lastModified());
    }

    @Override public Cursor queryDocument(String id,String[] projection) throws FileNotFoundException {
        MatrixCursor rows=new MatrixCursor(projection!=null?projection:DOC_COLUMNS);
        addDocument(rows,id);
        return rows;
    }

    @Override public Cursor queryChildDocuments(String parent,String[] projection,String sortOrder)
            throws FileNotFoundException {
        if(!ROOT.equals(parent)) throw new FileNotFoundException(parent);
        MatrixCursor rows=new MatrixCursor(projection!=null?projection:DOC_COLUMNS);
        if(save().isFile()) addDocument(rows,SAVE);
        return rows;
    }

    @Override public boolean isChildDocument(String parent,String child) {
        return ROOT.equals(parent) && SAVE.equals(child);
    }

    @Override public ParcelFileDescriptor openDocument(String id,String mode,CancellationSignal cancellation)
            throws FileNotFoundException {
        if(!SAVE.equals(id) || !"r".equals(mode)) throw new FileNotFoundException(id);
        // The core replaces the file atomically. An open descriptor keeps
        // the same completed snapshot even if another save occurs.
        return ParcelFileDescriptor.open(save(),ParcelFileDescriptor.MODE_READ_ONLY);
    }
}
