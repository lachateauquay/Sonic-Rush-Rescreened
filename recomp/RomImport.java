package org.rescreened.rush;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.TextView;
import android.view.Gravity;
import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;

/** Gate native startup on a verified private copy. No persistent URI grant needed. */
final class RomImport {
    private static final int PICK=302;
    private static final int SIZE=67108864;
    private static final String SHA256="9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986";
    private static final ExecutorService worker=Executors.newSingleThreadExecutor();
    private final Activity host;
    private final Runnable ready;
    private final File rom;
    private boolean picking;

    RomImport(Activity host,Runnable ready) {
        this.host=host;
        this.ready=ready;
        rom=new File(host.getFilesDir(),"game.nds");
    }
    void begin(Bundle state) {
        picking=state!=null && state.getBoolean("romPicker");
        if(!picking) check(null);
    }
    void save(Bundle state) { state.putBoolean("romPicker",picking); }
    private void pick() {
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            picking=true;
            host.startActivityForResult(intent,PICK);
        } catch(android.content.ActivityNotFoundException e) {
            picking=false;
            retry("Enable the Android Files app to select your ROM.");
        }
    }
    void result(int request,int result,Intent data) {
        if(request!=PICK) return;
        picking=false;
        Uri uri=result==Activity.RESULT_OK && data!=null ? data.getData() : null;
        if(uri==null) retry("Select your Sonic Rush (USA) .nds file to play.");
        else check(uri);
    }
    private void retry(String message) {
        new AlertDialog.Builder(host).setTitle("Sonic Rush ROM required")
            .setMessage(message).setPositiveButton("Choose file",(d,b)->pick())
            .setNegativeButton("Exit",(d,b)->host.finish())
            .setOnCancelListener(d->host.finish()).show();
    }
    private void check(Uri uri) {
        TextView status=new TextView(host);
        status.setGravity(Gravity.CENTER);
        status.setText(uri==null ? "Checking ROM..." : "Importing Sonic Rush (USA)...");
        host.setContentView(status);
        worker.execute(()->{
            String error=null;
            try {
                boolean ok=uri==null && rom.isFile() && verify(null,false);
                if(!ok) ok=verify(uri,true);
                if(!ok) error="Select an unmodified Sonic Rush (USA) .nds file (64 MiB). Extract ZIP archives first.";
            } catch(IOException | RuntimeException e) {
                error="Could not read or store the ROM. Check file access and free space, then try again.";
            }
            final String message=error;
            host.runOnUiThread(()->{
                if(host.isFinishing() || host.isDestroyed()) return;
                if(message==null) ready.run();
                else retry(message);
            });
        });
    }
    private boolean verify(Uri uri,boolean install) throws IOException {
        MessageDigest digest;
        try { digest=MessageDigest.getInstance("SHA-256"); }
        catch(NoSuchAlgorithmException e) { throw new AssertionError(e); }
        File temp=new File(host.getFilesDir(),"game.nds.part");
        try {
            int total=0;
            try(InputStream in=!install ? new FileInputStream(rom) :
                    uri==null ? host.getAssets().open("game.nds") : host.getContentResolver().openInputStream(uri);
                OutputStream out=install ? new FileOutputStream(temp) : null) {
                if(in==null) throw new IOException("No stream");
                byte[] buf=new byte[65536];
                for(int n;(n=in.read(buf))!=-1;) {
                    total+=n;
                    if(total>SIZE) return false;
                    digest.update(buf,0,n);
                    if(out!=null) out.write(buf,0,n);
                }
            }
            if(total!=SIZE) return false;
            StringBuilder hash=new StringBuilder();
            for(byte b:digest.digest()) hash.append(String.format("%02x",b & 255));
            if(!SHA256.contentEquals(hash)) return false;
            if(install) Files.move(temp.toPath(),rom.toPath(),StandardCopyOption.ATOMIC_MOVE);
            return true;
        } finally { temp.delete(); }
    }
}
