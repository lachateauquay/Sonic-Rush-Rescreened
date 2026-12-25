#include <cstdio>
#include <unistd.h>

#if defined(RUSH_ANDROID_PGO_TRAIN)
extern "C" void __llvm_profile_set_filename(const char*);
extern "C" int __llvm_profile_write_file();

namespace {
int windowFrames;

int writeProfile(const char* path) {
    __llvm_profile_set_filename(path);
    return __llvm_profile_write_file();
}
}
#endif

// Keep the training-only code out of the profiled frontend's control flow.
void android_write_training_profile() {
#if defined(RUSH_ANDROID_PGO_TRAIN)
    std::fprintf(stderr,"profile write result=%d\n",writeProfile("rush-training.profraw"));
#endif
}

void android_start_training_window(int scenario) {
#if defined(RUSH_ANDROID_PGO_TRAIN)
    if (!scenario) return;
    if (auto* file = std::fopen("profile-window.once", "r")) {
        int frames = 0;
        if (std::fscanf(file, "%d", &frames) == 1 && frames > 0 && frames <= 36000)
            windowFrames = frames;
        std::fclose(file);
        unlink("profile-window.once");
    }
#endif
}

void android_sample_training_window(int age) {
#if defined(RUSH_ANDROID_PGO_TRAIN)
    if (!windowFrames) return;
    if (age == 1) {
        const int result = writeProfile("profile-start.profraw");
        std::fprintf(stderr,"profile window start age=%d result=%d\n",age,result);
        if (result) windowFrames = 0;
    } else if (age == windowFrames + 1) {
        windowFrames = 0;
        const int result = writeProfile("profile-end.profraw");
        std::fprintf(stderr,"profile window end age=%d result=%d\n",age,result);
    }
#endif
}
