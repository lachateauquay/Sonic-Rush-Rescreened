/* Extract ROM artwork with the packaged, isolated Python runtime. */
#include <Python.h>
#include <dlfcn.h>

#define CHECK(expr) do { PyStatus status=(expr); if(PyStatus_Exception(status)) { \
    fprintf(stderr,"%s\n",status.err_msg); return 2; } } while(0)

int main(int argc,char **argv) {
    if(argc!=4) return 2; /* script zip, validated ROM, output directory */
    const char *modules[]={"_struct","_sha1","_sha2","_sha3","_md5","_blake2",
                           "math","_random","_bisect","binascii","zlib",NULL};
    for(int i=0;modules[i];++i) {
        char library[64],symbol[64];
        snprintf(library,sizeof library,"libpy%s.so",modules[i]);
        snprintf(symbol,sizeof symbol,"PyInit_%s",modules[i]);
        void *handle=dlopen(library,RTLD_NOW);
        if(!handle) { fprintf(stderr,"%s\n",dlerror()); return 2; }
        PyObject *(*init)(void)=dlsym(handle,symbol);
        if(!init || PyImport_AppendInittab(modules[i],init)) return 2;
    }
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.site_import=0;
    config.write_bytecode=0;
    config.module_search_paths_set=1;
    wchar_t *zip=Py_DecodeLocale(argv[1],NULL);
    if(!zip) return 2;
    CHECK(PyWideStringList_Append(&config.module_search_paths,zip));
    PyMem_RawFree(zip);
    CHECK(PyConfig_SetBytesArgv(&config,argc,argv));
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
