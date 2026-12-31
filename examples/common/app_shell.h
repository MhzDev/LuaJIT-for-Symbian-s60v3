#ifndef LJ_EXAMPLES_COMMON_APP_SHELL_H
#define LJ_EXAMPLES_COMMON_APP_SHELL_H

#include <aknappui.h>
#include <akndoc.h>
#include <aknapp.h>
#include <coecntrl.h>
#include <e32keys.h>
#include <w32std.h>
#include <stdarg.h>
#include <stddef.h>

/* ESTLIB's C runtime init has C++ linkage (_Z6__crt0RiRPPcS2_). */
int __crt0(int &argc, char **&argv, char **&envp);

extern "C" {
int snprintf(char *str, size_t size, const char *fmt, ...);
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
}

static inline TBool IsVolumeRotateKey(const TKeyEvent &aKeyEvent) {
    TUint code = aKeyEvent.iCode;
    return code == EKeyIncVolume || code == EKeyDecVolume ||
           aKeyEvent.iScanCode == EStdKeyIncVolume ||
           aKeyEvent.iScanCode == EStdKeyDecVolume;
}

static inline void ToggleAppOrientationL(CAknAppUi *aUi, CCoeControl *aView) {
    TRect r = aView ? aView->Rect() : aUi->ApplicationRect();
    TBool isLandscape = (r.Width() >= r.Height());
    aUi->SetOrientationL(isLandscape ? CAknAppUi::EAppUiOrientationPortrait
                                     : CAknAppUi::EAppUiOrientationLandscape);
    if (aView) {
        aView->SetExtentToWholeScreen();
    }
}

#define LJ_DEFINE_AKN_APP(DocClass, AppClass, AppUiClass, AppUid) \
    class DocClass : public CAknDocument { \
    public: \
        DocClass(CEikApplication &aApp) : CAknDocument(aApp) {} \
    private: \
        CEikAppUi *CreateAppUiL() { \
            AppUiClass *ui = new AppUiClass; \
            if (!ui) User::Leave(KErrNoMemory); \
            return ui; \
        } \
    }; \
    class AppClass : public CAknApplication { \
    private: \
        CApaDocument *CreateDocumentL() { \
            DocClass *doc = new DocClass(*this); \
            if (!doc) User::Leave(KErrNoMemory); \
            return doc; \
        } \
        TUid AppDllUid() const { return TUid::Uid(AppUid); } \
    }; \
    static CApaApplication *NewApplication() { \
        return new AppClass; \
    }

#endif
