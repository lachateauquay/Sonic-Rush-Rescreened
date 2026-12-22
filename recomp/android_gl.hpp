#pragma once
#include <GLES3/gl31.h>
#ifndef APIENTRYP
#define APIENTRYP GL_APIENTRYP
#endif
void android_dispatch_stats(unsigned polygons, unsigned variants);
inline void* glMapBuffer(GLenum target, GLenum) {
    GLint bytes=0;
    glGetBufferParameteriv(target, GL_BUFFER_SIZE, &bytes);
    return glMapBufferRange(target,0,bytes,GL_MAP_READ_BIT);
}
namespace melonDS {class GPU;}
void android_reference(melonDS::GPU&);
void android_compare(const unsigned*);
void android_submit();
GLint android_uniform(GLuint, unsigned);
