package org.rescreened.rush;

import android.util.Log;
import java.nio.*;
import static android.opengl.GLES30.*;

// Resolve the DS color-effects stage at native LCD resolution, before scaling.
final class Effects {
    private final int program, commands, fbo, result;
    private final IntBuffer check;
    private int draws, mismatches, checked;

    Effects(boolean verify) {
        check=verify ? Display.buffer(256*384) : null;
        program=Display.link(
            "precision highp int; precision highp float; uniform highp usampler2D cmd;"+
            "out vec4 color; uvec3 rgb(uint n){return (uvec3(n)>>uvec3(0,8,16))&63u;}"+
            "void main(){ivec2 p=ivec2(gl_FragCoord.xy);uint a=texelFetch(cmd,p,0).r;"+
            "if((a>>24u)==255u || a==0u){color=vec4(vec3((uvec3(a)>>uvec3(16,8,0))&255u)/255.,1.);return;}"+
            "uint b=texelFetch(cmd,p+ivec2(0,384),0).r;"+
            "uint fx=((a>>6u)&3u)|((a>>12u)&4u);uint x=(b>>24u)&31u;"+
            "uint y=(b>>29u)|((b>>19u)&24u);uvec3 c=rgb(a);"+
            "if(fx==1u)c=min((c*x+rgb(b)*y+8u)>>4u,uvec3(63u));"+
            "if(fx==2u)c+=((63u-c)*x+8u)>>4u;"+
            "if(fx==3u)c-=(c*x+7u)>>4u;"+
            "if(fx==4u)c=(c*(x+1u)+rgb(b)*(31u-x)+16u)>>5u;"+
            "uint m=a>>29u;uint v=(a>>24u)&31u;"+
            "if(m==1u)c+=((63u-c)*v)>>4u;"+
            "if(m==2u)c-=(c*v+15u)>>4u;"+
            "color=vec4(vec3((c<<2u)|(c>>4u))/255.,1.);}");
        commands=Display.texture(GL_R32UI,768);
        result=Display.texture(GL_RGBA8,384);
        int[] id=new int[1];
        glGenFramebuffers(1,id,0);
        fbo=id[0];
        glBindFramebuffer(GL_FRAMEBUFFER,fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,result,0);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw new IllegalStateException("DS effects framebuffer incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER,0);
    }

    int resolve(IntBuffer data,int rows) {
        glBindTexture(GL_TEXTURE_2D,commands);
        for(int i=0;i<2;++i) {
            data.position(i*rows*256);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,i*384,256,rows,GL_RED_INTEGER,GL_UNSIGNED_INT,data);
        }
        glBindFramebuffer(GL_FRAMEBUFFER,fbo);
        glDisable(GL_DITHER);
        glViewport(0,0,256,rows);
        glUseProgram(program);
        glDrawArrays(GL_TRIANGLES,0,3);
        if(check!=null && draws++%30==0) {
            glReadPixels(0,0,256,rows,GL_RGBA,GL_UNSIGNED_BYTE,check);
            for(int i=0;i<rows*256;++i) {
                int a=data.get(i);
                if((a>>>24)==255 || a==0) continue;
                ++checked;
                int ref=data.get(i+2*rows*256);
                int got=Integer.reverseBytes(check.get(i))>>>8;
                if((ref&0xffffff)!=got) ++mismatches;
            }
            Log.i("Recomp","effects checked="+checked+" mismatches="+mismatches+" gl="+glGetError());
        }
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        return result;
    }
}
