/* Extract ROM artwork with the packaged, isolated Python runtime. */
#include <Python.h>
#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>

#define CHECK(expr) do { PyStatus status=(expr); if(PyStatus_Exception(status)) { \
    __android_log_print(ANDROID_LOG_ERROR,"RushImport","%s",status.err_msg); \
    PyConfig_Clear(&config); return 2; } } while(0)

static int prepare(char **argv) {
    /* The module table survives Py_FinalizeEx and subsequent import attempts. */
    static int registered;
    const char *modules[]={"_struct","_sha1","_sha2","_sha3","_md5","_blake2",
                           "math","_random","_bisect","binascii","zlib",NULL};
    for(;modules[registered];++registered) {
        const char *module=modules[registered];
        char library[64],symbol[64];
        snprintf(library,sizeof library,"libpy%s.so",module);
        snprintf(symbol,sizeof symbol,"PyInit_%s",module);
        void *handle=dlopen(library,RTLD_NOW);
        if(!handle) {
            __android_log_print(ANDROID_LOG_ERROR,"RushImport","%s",dlerror());
            return 2;
        }
        PyObject *(*init)(void)=dlsym(handle,symbol);
        if(!init || PyImport_AppendInittab(module,init)) {
            dlclose(handle);
            return 2;
        }
    }
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.site_import=0;
    config.write_bytecode=0;
    config.module_search_paths_set=1;
    wchar_t *zip=Py_DecodeLocale(argv[1],NULL);
    if(!zip) { PyConfig_Clear(&config); return 2; }
    PyStatus append=PyWideStringList_Append(&config.module_search_paths,zip);
    PyMem_RawFree(zip);
    CHECK(append);
    CHECK(PyConfig_SetBytesArgv(&config,4,argv));
    CHECK(Py_InitializeFromConfig(&config));
    PyConfig_Clear(&config);
    int result=PyRun_SimpleString(
        "import sys\n"
        "from pathlib import Path\n"
        "from runtime_art import prepare\n"
        "prepare(Path(sys.argv[2]), Path(sys.argv[3]))\n");
    if(Py_FinalizeEx()<0) return 2;
    return result!=0;
}

JNIEXPORT jboolean JNICALL Java_org_rescreened_rush_RomImport_extractArtwork(
    JNIEnv *env,jclass type,jstring script,jstring rom,jstring output) {
    (void)type;
    jstring inputs[]={script,rom,output};
    const char *paths[3]={NULL};
    int result=2;
    for(int i=0;i<3;++i) {
        paths[i]=(*env)->GetStringUTFChars(env,inputs[i],NULL);
        if(!paths[i]) goto cleanup;
    }
    char *argv[]={"artprep",(char *)paths[0],(char *)paths[1],(char *)paths[2],NULL};
    result=prepare(argv);
cleanup:
    for(int i=0;i<3;++i) {
        if(paths[i]) (*env)->ReleaseStringUTFChars(env,inputs[i],paths[i]);
    }
    return result==0 ? JNI_TRUE : JNI_FALSE;
}
