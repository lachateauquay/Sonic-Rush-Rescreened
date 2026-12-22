// Compile on the build PC. The game needs no shader compiler at runtime.
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
int main(int argc,char** argv) {
    if(argc!=2) return 1;
    FILE* out=fopen(argv[1],"w");
    if(!out) return 1;
    for(int i=0;i<2;i++) {
        ID3DBlob *code=nullptr,*errors=nullptr;
        auto hr=D3DCompileFromFile(L"recomp/desktop/display.hlsl",nullptr,nullptr,
            i?"pixel":"vertex",i?"ps_4_0":"vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors);
        if(errors) { fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr); errors->Release(); }
        if(FAILED(hr)) return 1;
        fprintf(out,"static constexpr unsigned char %sCode[]={",i?"pixel":"vertex");
        for(size_t j=0;j<code->GetBufferSize();++j)
            fprintf(out,"%d,",static_cast<unsigned char*>(code->GetBufferPointer())[j]);
        fprintf(out,"};\n");
        code->Release();
    }
    return fclose(out);
}
