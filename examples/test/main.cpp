/*
 * Standalone Symbian S60v3 (EKA2) Avkon Test & Benchmark App for LuaJIT S60v3.
 * Links directly against libluajit.a with no external runtime dependencies.
 */
#include <e32base.h>
#include <e32std.h>
#include <e32keys.h>
#include <w32std.h>
#include <coemain.h>
#include <coecntrl.h>
#include <eikenv.h>
#include <eikspane.h>
#include <eikbtgpc.h>
#include <eikstart.h>
#include <aknapp.h>
#include <akndoc.h>
#include <aknappui.h>
#include <avkon.hrh>
#include <hal.h>
#include <gdi.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "app_config.h"
#include "app_shell.h"
#include "console_view.h"
#include "test_suite.h"

#ifndef LJTEST_APP_UID
#define LJTEST_APP_UID 0xE57A95F1
#endif
#ifndef LJTEST_TARGET_NAME
#define LJTEST_TARGET_NAME "unknown"
#endif

/* ---------------- Log file (flush/close on every line) ---------------- */

static char g_log_path[32] = "E:\\luajit_test.log";
static char g_log_dir[8]   = "E:\\";
static char g_data_dir[32] = "E:\\data\\luajit_test\\";

static void data_dir_init(void) {
    TFileName fn = RProcess().FileName();
    if (fn.Length() >= 2 && fn[1] == ':') {
        TUint16 drv = fn[0];
        if (drv >= 'a' && drv <= 'z') drv = (TUint16)(drv - ('a' - 'A'));
        if (drv >= 'A' && drv <= 'Z') {
            snprintf(g_data_dir, sizeof(g_data_dir), "%c:\\data\\luajit_test\\", (char)drv);
        }
    }
}

static void log_init(void) {
    FILE *fp = fopen("E:\\luajit_test.log", "w");
    if (fp) {
        strcpy(g_log_path, "E:\\luajit_test.log");
        strcpy(g_log_dir, "E:\\");
        fputs("=== LuaJIT S60v3 Test ===\n", fp);
        fclose(fp);
        return;
    }
    fp = fopen("C:\\luajit_test.log", "w");
    if (fp) {
        strcpy(g_log_path, "C:\\luajit_test.log");
        strcpy(g_log_dir, "C:\\");
        fputs("=== LuaJIT S60v3 Test ===\n", fp);
        fclose(fp);
    }
}

static void log_line(const char *line) {
    FILE *fp = fopen(g_log_path, "a");
    if (!fp) return;
    fputs(line, fp);
    fputc('\n', fp);
    fclose(fp);
}

/* ---------------- Host callbacks for test_suite.c ---------------- */

extern "C" unsigned int ljtest_now_ms(void) {
    static TInt s_period_us = 0;
    if (s_period_us == 0) {
        if (HAL::Get(HALData::ENanoTickPeriod, s_period_us) != KErrNone || s_period_us <= 0) {
            s_period_us = 15625;
        }
    }
    TUint32 ticks = User::NTickCount();
    TUint64 us = (TUint64)ticks * (TUint64)s_period_us;
    return (unsigned int)(us / 1000u);
}

extern "C" unsigned int ljtest_now_us(void) {
    static TInt s_freq = -1;
    static TInt s_counts_up = 1;
    if (s_freq == -1) {
        if (HAL::Get(HALData::EFastCounterFrequency, s_freq) != KErrNone || s_freq <= 0) {
            s_freq = 0;
        } else {
            TInt up = 1;
            if (HAL::Get(HALData::EFastCounterCountsUp, up) == KErrNone) {
                s_counts_up = up ? 1 : 0;
            }
        }
    }
    if (s_freq <= 0) {
        return ljtest_now_ms() * 1000u;
    }
    TUint32 fc = User::FastCounter();
    if (!s_counts_up) fc = (TUint32)(0u - fc);
    TUint64 us = ((TUint64)fc * 1000000ULL) / (TUint64)s_freq;
    return (unsigned int)us;
}

extern "C" void ljtest_sys_info(char *buf, size_t sz) {
    TInt free_ram = -1, arch = -1, clock = -1, fpu = -1;
    if (HAL::Get(HALData::EMemoryRAMFree, free_ram) != KErrNone) free_ram = -1;
    if (HAL::Get(HALData::ECPUArch, arch) != KErrNone) arch = -1;
    if (HAL::Get(HALData::ECPUSpeed, clock) != KErrNone) clock = -1;
    if (HAL::Get(HALData::EHardwareFloatingPoint, fpu) != KErrNone) fpu = -1;
    snprintf(buf, sz, "ram=%dKB arch=%d clk=%d fpu=%d",
             (free_ram >= 0) ? (int)(free_ram / 1024) : -1,
             (int)arch, (int)clock, (int)fpu);
}

extern "C" const char *ljtest_log_dir(void) {
    return g_log_dir;
}

extern "C" const char *ljtest_data_dir(void) {
    return g_data_dir;
}

extern "C" int ljtest_symbian_err(void) {
    TInt val = 0;
    TInt err = HAL::Get((HALData::TAttribute)99999, val);
    return (int)((err != KErrNone) ? err : KErrNotSupported);
}

extern "C" int ljtest_free_ram_kb(void) {
    TInt fr = -1;
    if (HAL::Get(HALData::EMemoryRAMFree, fr) != KErrNone || fr < 0) return -1;
    return (int)(fr / 1024);
}

/* ---------------- UI View (scrolling log) ---------------- */

class CLuaJitTestView : public CLuaConsoleViewBase {
public:
    void AddLine(const char *aText, TInt aColor) {
        if (!aText) aText = "";
        const CFont *font = SelectFont();
        TInt maxW = (Rect().Width() > 16) ? (Rect().Width() - 8) : 312;
        TInt len = (TInt)strlen(aText);
        if (len == 0) {
            PushRawLine("", aColor);
            ScrollToBottom();
            DrawNow();
            return;
        }
        TInt pos = 0;
        TBool cont = EFalse;
        while (pos < len) {
            char row[KConsoleLineLen];
            TInt prefixLen = 0;
            if (cont) {
                row[0] = ' ';
                row[1] = ' ';
                prefixLen = 2;
            }
            TInt availChars = KConsoleLineLen - 1 - prefixLen;
            TInt rem = len - pos;
            TInt chunkLen = (rem < availChars) ? rem : availChars;
            TInt fit = chunkLen;
            if (font) {
                TBuf<KConsoleLineLen> ubuf;
                for (TInt i = 0; i < prefixLen; ++i) ubuf.Append((TUint16)' ');
                AppendAsciiN(ubuf, aText + pos, chunkLen);
                TInt tc = font->TextCount(ubuf, maxW);
                if (tc <= prefixLen) {
                    fit = 1;
                } else {
                    fit = tc - prefixLen;
                }
            }
            if (pos + fit < len && fit > 1) {
                TInt brk = -1;
                for (TInt i = fit - 1; i >= fit / 2; --i) {
                    if (aText[pos + i] == ' ') { brk = i; break; }
                }
                if (brk > 0) fit = brk;
            }
            if (fit > availChars) fit = availChars;
            if (fit <= 0) fit = 1;
            memcpy(row + prefixLen, aText + pos, (size_t)fit);
            row[prefixLen + fit] = '\0';
            PushRawLine(row, aColor);
            pos += fit;
            while (pos < len && aText[pos] == ' ') ++pos;
            cont = ETrue;
        }
        ScrollToBottom();
        DrawNow();
    }

private:
    void Draw(const TRect &aRect) const {
        CWindowGc &gc = SystemGc();
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(KRgbBlack);
        gc.DrawRect(aRect);

        const CFont *font = SelectFont();
        if (!font) return;

        gc.UseFont(font);
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        TInt baseline = font->AscentInPixels() + 2;
        DrawLines(gc, font, 4, baseline, Rect().Height(), EFalse);
        gc.DiscardFont();
    }
};

/* ---------------- Avkon Application Shell ---------------- */

class CLuaJitTestAppUi : public CAknAppUi {
public:
    CLuaJitTestAppUi()
        : iView(NULL), iIdle(NULL), iNext(0), iPass(0), iFail(0), iBench(0), iDone(EFalse) {}

    ~CLuaJitTestAppUi() {
        if (iIdle) {
            iIdle->Cancel();
            delete iIdle;
            iIdle = NULL;
        }
        if (iView) {
            RemoveFromStack(iView);
            delete iView;
            iView = NULL;
        }
    }

    void ConstructL() {
        BaseConstructL(EAknEnableSkin);
        CEikStatusPane *sp = StatusPane();
        if (sp) sp->MakeVisible(EFalse);
        if (Cba()) Cba()->MakeVisible(EFalse);
        SetOrientationL(EAppUiOrientationUnspecified);

        iView = new CLuaJitTestView;
        if (!iView) User::Leave(KErrNoMemory);
        iView->SetMopParent(this);
        iView->ConstructL();
        AddToStackL(iView);

        char hdr[KConsoleLineLen];
        snprintf(hdr, sizeof(hdr), "LuaJIT Test [%s] -> %s", LJTEST_TARGET_NAME, g_log_path);
        iView->AddLine(hdr, COL_WHITE);
        log_line(hdr);

        iIdle = CIdle::NewL(CActive::EPriorityIdle);
        iIdle->Start(TCallBack(StepCb, this));
    }

    void HandleResourceChangeL(TInt aType) {
        CAknAppUi::HandleResourceChangeL(aType);
        if (aType == KEikDynamicLayoutVariantSwitch && iView) {
            iView->SetExtentToWholeScreen();
            iView->Scroll(0);
        }
    }

private:
    static TInt StepCb(TAny *aSelf) {
        return static_cast<CLuaJitTestAppUi *>(aSelf)->Step();
    }

    TInt Step() {
        if (iDone) return EFalse;
        TInt total = ljtest_count();
        if (iNext >= total) {
            iDone = ETrue;
            char sum[KConsoleLineLen];
            snprintf(sum, sizeof(sum), "DONE: %d pass, %d fail, %d bench",
                     iPass, iFail, iBench);
            log_line(sum);
            iView->AddLine(sum, (iFail == 0) ? COL_GREEN : COL_RED);
            iView->AddLine("Up/Down scroll, Vol rotate, 0/C quit", COL_WHITE);
            return EFalse;
        }

        const char *name = ljtest_name(iNext);
        char runbuf[KConsoleLineLen];
        snprintf(runbuf, sizeof(runbuf), "RUN %s", name);
        log_line(runbuf);

        static char detail[192];
        int ms = 0;
        int rc = ljtest_run_one(iNext, detail, sizeof(detail), &ms);
        User::ResetInactivityTime();

        const char *tag = "INFO";
        TInt col = COL_WHITE;
        if (rc == LJTEST_PASS)       { tag = "PASS";  col = COL_GREEN; ++iPass;  }
        else if (rc == LJTEST_FAIL)  { tag = "FAIL";  col = COL_RED;   ++iFail;  }
        else if (rc == LJTEST_BENCH) { tag = "BENCH"; col = COL_CYAN;  ++iBench; }

        char out[280];
        snprintf(out, sizeof(out), "[%s] %s (%dms) %s", tag, name, ms, detail);
        log_line(out);
        iView->AddLine(out, col);

        ++iNext;
        return ETrue;
    }

    void HandleCommandL(TInt aCommand) {
        if (aCommand == EEikCmdExit || aCommand == EAknSoftkeyExit) {
            Exit();
        }
    }

    void ToggleOrientationL() {
        ToggleAppOrientationL(this, iView);
        if (iView) iView->Scroll(0);
    }

    TKeyResponse HandleKeyEventL(const TKeyEvent &aKeyEvent, TEventCode aType) {
        if (aType != EEventKey) return EKeyWasNotConsumed;
        if (IsVolumeRotateKey(aKeyEvent)) {
            ToggleOrientationL();
            return EKeyWasConsumed;
        }
        if (aKeyEvent.iCode == EKeyUpArrow) {
            if (iView) iView->Scroll(-1);
            return EKeyWasConsumed;
        }
        if (aKeyEvent.iCode == EKeyDownArrow) {
            if (iView) iView->Scroll(1);
            return EKeyWasConsumed;
        }
        if (aKeyEvent.iCode == '0' || aKeyEvent.iCode == EKeyBackspace) {
            Exit();
            return EKeyWasConsumed;
        }
        return EKeyWasNotConsumed;
    }

    void HandleWsEventL(const TWsEvent &aEvent, CCoeControl *aDestination) {
        if (aEvent.Type() == KAknUidValueEndKeyCloseEvent) {
            Exit();
            return;
        }
        CAknAppUi::HandleWsEventL(aEvent, aDestination);
    }

    CLuaJitTestView *iView;
    CIdle *iIdle;
    TInt iNext;
    TInt iPass;
    TInt iFail;
    TInt iBench;
    TBool iDone;
};

LJ_DEFINE_AKN_APP(CLuaJitTestDocument, CLuaJitTestApplication, CLuaJitTestAppUi, LJTEST_APP_UID)

/* ---------------- EKA2 Process/Thread Entry ---------------- */

TInt E32Main() {
    int argc = 0;
    char **argv = NULL;
    char **envp = NULL;
    __crt0(argc, argv, envp);
    data_dir_init();
    log_init();
    /* Do NOT switch to EFpModeRunFast: keep standard IEEE mode for NaN/Inf tests. */
    return EikStart::RunApplication(NewApplication);
}
