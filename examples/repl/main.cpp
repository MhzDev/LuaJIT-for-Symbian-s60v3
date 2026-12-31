/*
 * Standalone Symbian S60v3 (EKA2) Interactive LuaJIT REPL & Script Runner.
 * Links directly against libluajit.a with CAPABILITY NONE.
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

extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
#include "luajit.h"
#include "luajit_symbian.h"
}

#include "app_config.h"
#include "app_shell.h"
#include "console_view.h"

#ifndef LJREPL_APP_UID
#define LJREPL_APP_UID 0xE57A95F2
#endif
#ifndef LJREPL_TARGET_NAME
#define LJREPL_TARGET_NAME "unknown"
#endif

/* ---------------- Limits ---------------- */

static const TInt KInputMax   = 256;
static const TInt KHistoryMax = 16;

class CLuaReplView;
class CLuaReplAppUi;

static CLuaReplView  *g_view  = NULL;
static CLuaReplAppUi *g_appui = NULL;
static TBool          g_exit_requested = EFalse;

/* ---------------- Console UI View ---------------- */

class CLuaReplView : public CLuaConsoleViewBase {
public:
    CLuaReplView()
        : iInputLen(0), iCursor(0) {
        iInput[0] = '\0';
    }

    void AddLine(const char *aText, TInt aColor) {
        if (!aText) aText = "";
        const CFont *font = SelectFont();
        TInt maxW = (Rect().Width() > 16) ? (Rect().Width() - 10) : 310;
        TInt len = (TInt)strlen(aText);
        if (len == 0) {
            PushRawLine("", aColor);
            ScrollToBottom();
            DrawNow();
            return;
        }
        TInt pos = 0;
        while (pos < len) {
            const char *nl = strchr(aText + pos, '\n');
            TInt segLen = nl ? (TInt)(nl - (aText + pos)) : (len - pos);
            if (segLen == 0) {
                PushRawLine("", aColor);
                pos = nl ? (pos + 1) : len;
                continue;
            }
            TInt segPos = 0;
            while (segPos < segLen) {
                TInt rem = segLen - segPos;
                TInt chunkLen = (rem < KConsoleLineLen - 1) ? rem : (KConsoleLineLen - 1);
                TInt fit = chunkLen;
                if (font) {
                    TBuf<KConsoleLineLen> ubuf;
                    AppendAsciiN(ubuf, aText + pos + segPos, chunkLen);
                    TInt tc = font->TextCount(ubuf, maxW);
                    fit = (tc > 0) ? tc : 1;
                }
                if (fit > KConsoleLineLen - 1) fit = KConsoleLineLen - 1;
                char row[KConsoleLineLen];
                memcpy(row, aText + pos + segPos, (size_t)fit);
                row[fit] = '\0';
                PushRawLine(row, aColor);
                segPos += fit;
            }
            pos += segLen + (nl ? 1 : 0);
        }
        ScrollToBottom();
        DrawNow();
    }

    void SetInput(const char *aText) {
        if (!aText) aText = "";
        strncpy(iInput, aText, KInputMax - 1);
        iInput[KInputMax - 1] = '\0';
        iInputLen = (TInt)strlen(iInput);
        iCursor = iInputLen;
        DrawNow();
    }

    const char *InputText() const { return iInput; }

    void InsertChar(char aCh) {
        if (iInputLen >= KInputMax - 1) return;
        for (TInt i = iInputLen; i >= iCursor; --i) {
            iInput[i + 1] = iInput[i];
        }
        iInput[iCursor] = aCh;
        ++iInputLen;
        ++iCursor;
        DrawNow();
    }

    void Backspace() {
        if (iCursor <= 0) return;
        for (TInt i = iCursor - 1; i < iInputLen; ++i) {
            iInput[i] = iInput[i + 1];
        }
        --iInputLen;
        --iCursor;
        DrawNow();
    }

    void MoveCursor(TInt aDelta) {
        iCursor += aDelta;
        if (iCursor < 0) iCursor = 0;
        if (iCursor > iInputLen) iCursor = iInputLen;
        DrawNow();
    }

private:
    TInt HeaderHeight() const {
        return LineHeight() + 4;
    }

    TInt InputBarHeight() const {
        return LineHeight() + 6;
    }

    TInt VisibleLines() const {
        TInt lh = LineHeight();
        TInt h = Rect().Height() - HeaderHeight() - InputBarHeight() - 2;
        return (h > lh) ? (h / lh) : 1;
    }

    void Draw(const TRect &aRect) const {
        CWindowGc &gc = SystemGc();
        const TRect rect = Rect();
        const CFont *font = SelectFont();

        /* Background */
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(TRgb(16, 18, 24));
        gc.DrawRect(aRect);

        if (!font) return;
        gc.UseFont(font);
        TInt hdrH = HeaderHeight();
        TInt inpH = InputBarHeight();
        TInt inpTop = rect.Height() - inpH;

        /* Header bar */
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushColor(TRgb(30, 42, 62));
        gc.DrawRect(TRect(0, 0, rect.Width(), hdrH));
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        gc.SetPenColor(TRgb(80, 220, 255));
        TInt freeRamKb = -1;
        TInt fr = -1;
        if (HAL::Get(HALData::EMemoryRAMFree, fr) == KErrNone && fr >= 0) {
            freeRamKb = fr / 1024;
        }
        char hdr[KConsoleLineLen];
        TBuf<KConsoleLineLen> ubuf;
        if (freeRamKb >= 0) {
            snprintf(hdr, sizeof(hdr), "LuaJIT REPL [%s]  %dKB free", LJREPL_TARGET_NAME, (int)freeRamKb);
        } else {
            snprintf(hdr, sizeof(hdr), "LuaJIT REPL [%s]", LJREPL_TARGET_NAME);
        }
        AppendAscii(ubuf, hdr, KConsoleLineLen - 1);
        if (font->TextWidthInPixels(ubuf) > rect.Width() - 10) {
            ubuf.Zero();
            if (freeRamKb >= 0) {
                snprintf(hdr, sizeof(hdr), "REPL [%s] %dKB", LJREPL_TARGET_NAME, (int)freeRamKb);
            } else {
                snprintf(hdr, sizeof(hdr), "REPL [%s]", LJREPL_TARGET_NAME);
            }
            AppendAscii(ubuf, hdr, KConsoleLineLen - 1);
        }
        if (font->TextWidthInPixels(ubuf) > rect.Width() - 10) {
            ubuf.Zero();
            AppendAscii(ubuf, "LuaJIT REPL", KConsoleLineLen - 1);
        }
        gc.DrawText(ubuf, TPoint(5, font->AscentInPixels() + 2));

        /* Output lines */
        TInt baseline = hdrH + font->AscentInPixels() + 2;
        DrawLines(gc, font, 5, baseline, inpTop, ETrue);

        /* Input bar */
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(TRgb(26, 33, 46));
        gc.DrawRect(TRect(0, inpTop, rect.Width(), rect.Height()));
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        gc.SetPenColor(TRgb(70, 95, 130));
        gc.DrawLine(TPoint(0, inpTop), TPoint(rect.Width(), inpTop));

        TInt inpBase = inpTop + font->AscentInPixels() + 3;
        gc.SetPenColor(TRgb(90, 220, 255));
        _LIT(KPrompt, "> ");
        gc.DrawText(KPrompt, TPoint(5, inpBase));
        TInt promptW = font->TextWidthInPixels(KPrompt);

        /* Show trailing window of input if longer than screen width */
        TInt maxInpW = rect.Width() - promptW - 14;
        TInt start = 0;
        if (iCursor > 0) {
            while (start < iCursor) {
                TBuf<KInputMax> tmp;
                AppendAsciiN(tmp, iInput + start, iCursor - start);
                if (font->TextWidthInPixels(tmp) <= maxInpW) break;
                ++start;
            }
        }
        TBuf<KInputMax> inpBuf;
        AppendAsciiN(inpBuf, iInput + start, iInputLen - start);
        gc.SetPenColor(TRgb(245, 248, 252));
        gc.DrawText(inpBuf, TPoint(5 + promptW, inpBase));

        /* Caret */
        TBuf<KInputMax> beforeCursor;
        AppendAsciiN(beforeCursor, iInput + start, iCursor - start);
        TInt caretX = 5 + promptW + font->TextWidthInPixels(beforeCursor);
        gc.SetPenColor(TRgb(90, 220, 255));
        gc.DrawLine(TPoint(caretX, inpTop + 3), TPoint(caretX, rect.Height() - 3));
        gc.DrawLine(TPoint(caretX + 1, inpTop + 3), TPoint(caretX + 1, rect.Height() - 3));

        gc.DiscardFont();
    }

    char iInput[KInputMax];
    TInt iInputLen;
    TInt iCursor;
};

/* ---------------- Lua helpers ---------------- */

static int l_repl_print(lua_State *L) {
    int n = lua_gettop(L);
    char out[256];
    size_t pos = 0;
    out[0] = '\0';

    lua_getglobal(L, "tostring");
    for (int i = 1; i <= n; ++i) {
        lua_pushvalue(L, -1);
        lua_pushvalue(L, i);
        if (lua_pcall(L, 1, 1, 0) != 0) {
            const char *err = lua_tostring(L, -1);
            if (g_view) g_view->AddLine(err ? err : "tostring error", COL_RED);
            lua_pop(L, 2);
            return 0;
        }
        const char *s = lua_tostring(L, -1);
        if (!s) s = "";
        if (i > 1 && pos < sizeof(out) - 1) {
            out[pos++] = ' ';
            out[pos] = '\0';
        }
        size_t slen = strlen(s);
        size_t avail = sizeof(out) - 1 - pos;
        if (slen > avail) slen = avail;
        if (slen > 0) {
            memcpy(out + pos, s, slen);
            pos += slen;
            out[pos] = '\0';
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    if (g_view) g_view->AddLine(out, COL_WHITE);
    return 0;
}

static int l_repl_clear(lua_State * /*L*/) {
    if (g_view) g_view->Clear();
    return 0;
}

static int l_repl_exit(lua_State * /*L*/) {
    g_exit_requested = ETrue;
    return 0;
}

static int l_repl_run(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    char path[128];
    const char *candidates[2] = {
        "E:\\data\\luajit_repl\\",
        "C:\\data\\luajit_repl\\"
    };
    FILE *fp = NULL;
    for (int i = 0; i < 2; ++i) {
        snprintf(path, sizeof(path), "%s%s", candidates[i], name);
        fp = fopen(path, "rb");
        if (fp) {
            fclose(fp);
            break;
        }
    }
    if (!fp) {
        return luaL_error(L, "script not found: %s", name);
    }
    int status = luaL_loadfile(L, path);
    if (status == 0) status = lua_pcall(L, 0, LUA_MULTRET, 0);
    if (status != 0) {
        return lua_error(L);
    }
    return lua_gettop(L) - 1;
}

/* ---------------- Avkon Application Shell ---------------- */

class CLuaReplAppUi : public CAknAppUi {
public:
    CLuaReplAppUi() : iView(NULL), iL(NULL), iHistCount(0), iHistPos(0) {}

    ~CLuaReplAppUi() {
        g_view = NULL;
        g_appui = NULL;
        if (iL) {
            lua_close(iL);
            iL = NULL;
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

        iView = new CLuaReplView;
        if (!iView) User::Leave(KErrNoMemory);
        iView->SetMopParent(this);
        iView->ConstructL();
        AddToStackL(iView);
        g_view = iView;
        g_appui = this;

        iL = luaL_newstate();
        if (!iL) {
            iView->AddLine("Failed to allocate Lua state", COL_RED);
            return;
        }
        luaL_openlibs(iL);
        lj_symbian_autotune(iL, NULL);
        lua_register(iL, "print", l_repl_print);
        lua_register(iL, "clear", l_repl_clear);
        lua_register(iL, "exit",  l_repl_exit);
        lua_register(iL, "run",   l_repl_run);

        iView->AddLine(LUAJIT_VERSION "  (Lua 5.1 ABI)", COL_CYAN);
        iView->AddLine("Type Lua & press Enter. Helpers: run(\"demo.lua\") clear() exit()", COL_MUTED);
        iView->AddLine("Keys: Up/Down history, PgUp/PgDn scroll, Vol rotate, Esc exit", COL_MUTED);
        iView->AddLine("", COL_WHITE);

        /* Run a quick live sample on startup so the console immediately shows output. */
        EvalLine("2 + 2", EFalse);
        EvalLine("print(\"Ready! Try: run(\\\"demo.lua\\\")\")", EFalse);
    }

    void HandleResourceChangeL(TInt aType) {
        CAknAppUi::HandleResourceChangeL(aType);
        if (aType == KEikDynamicLayoutVariantSwitch && iView) {
            iView->SetExtentToWholeScreen();
            iView->Scroll(0);
        }
    }

private:
    void PushHistory(const char *aLine) {
        if (!aLine || !aLine[0]) return;
        if (iHistCount > 0 && strcmp(iHistory[iHistCount - 1], aLine) == 0) {
            iHistPos = iHistCount;
            return;
        }
        if (iHistCount >= KHistoryMax) {
            for (TInt i = 1; i < KHistoryMax; ++i) {
                memcpy(iHistory[i - 1], iHistory[i], KInputMax);
            }
            iHistCount = KHistoryMax - 1;
        }
        strncpy(iHistory[iHistCount], aLine, KInputMax - 1);
        iHistory[iHistCount][KInputMax - 1] = '\0';
        ++iHistCount;
        iHistPos = iHistCount;
    }

    void EvalLine(const char *aLine, TBool aAddHistory) {
        if (!iL || !iView || !aLine || !aLine[0]) return;

        if (aAddHistory) PushHistory(aLine);

        char echo[KInputMax + 4];
        snprintf(echo, sizeof(echo), "> %s", aLine);
        iView->AddLine(echo, COL_CYAN);

        /* Standard Lua REPL behavior: try "return <line>" first to print expressions. */
        char retBuf[KInputMax + 8];
        snprintf(retBuf, sizeof(retBuf), "return %s", aLine);
        int topBefore = lua_gettop(iL);
        int status = luaL_loadbuffer(iL, retBuf, strlen(retBuf), "=repl");
        if (status != 0) {
            lua_pop(iL, 1);
            status = luaL_loadbuffer(iL, aLine, strlen(aLine), "=repl");
        }
        if (status == 0) {
            status = lua_pcall(iL, 0, LUA_MULTRET, 0);
        }
        if (status != 0) {
            const char *err = lua_tostring(iL, -1);
            iView->AddLine(err ? err : "error", COL_RED);
            lua_settop(iL, topBefore);
        } else {
            int nres = lua_gettop(iL) - topBefore;
            if (nres > 0) {
                lua_pushcfunction(iL, l_repl_print);
                lua_insert(iL, topBefore + 1);
                if (lua_pcall(iL, nres, 0, 0) != 0) {
                    const char *err = lua_tostring(iL, -1);
                    iView->AddLine(err ? err : "print error", COL_RED);
                    lua_pop(iL, 1);
                }
            }
            lua_settop(iL, topBefore);
        }

        if (g_exit_requested) {
            Exit();
        }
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
        if (aType != EEventKey || !iView) return EKeyWasNotConsumed;
        TUint code = aKeyEvent.iCode;

        if (IsVolumeRotateKey(aKeyEvent)) {
            ToggleOrientationL();
            return EKeyWasConsumed;
        }

        if (code == EKeyEscape) {
            Exit();
            return EKeyWasConsumed;
        }
        if (code == EKeyEnter || code == EKeyLineFeed) {
            char line[KInputMax];
            strncpy(line, iView->InputText(), KInputMax - 1);
            line[KInputMax - 1] = '\0';
            iView->SetInput("");
            EvalLine(line, ETrue);
            return EKeyWasConsumed;
        }
        if (code == EKeyBackspace || code == EKeyDelete) {
            iView->Backspace();
            return EKeyWasConsumed;
        }
        if (code == EKeyLeftArrow) {
            iView->MoveCursor(-1);
            return EKeyWasConsumed;
        }
        if (code == EKeyRightArrow) {
            iView->MoveCursor(1);
            return EKeyWasConsumed;
        }
        if (code == EKeyUpArrow) {
            if (iHistPos > 0) {
                --iHistPos;
                iView->SetInput(iHistory[iHistPos]);
            }
            return EKeyWasConsumed;
        }
        if (code == EKeyDownArrow) {
            if (iHistPos < iHistCount - 1) {
                ++iHistPos;
                iView->SetInput(iHistory[iHistPos]);
            } else {
                iHistPos = iHistCount;
                iView->SetInput("");
            }
            return EKeyWasConsumed;
        }
        if (code == EKeyPageUp) {
            iView->Scroll(-5);
            return EKeyWasConsumed;
        }
        if (code == EKeyPageDown) {
            iView->Scroll(5);
            return EKeyWasConsumed;
        }
        if (code == 0x0C) { /* Ctrl+L */
            iView->Clear();
            return EKeyWasConsumed;
        }
        if (code >= 0x20 && code <= 0x7E) {
            iView->InsertChar((char)code);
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

    CLuaReplView *iView;
    lua_State    *iL;
    char          iHistory[KHistoryMax][KInputMax];
    TInt          iHistCount;
    TInt          iHistPos;
};

LJ_DEFINE_AKN_APP(CLuaReplDocument, CLuaReplApplication, CLuaReplAppUi, LJREPL_APP_UID)

/* ---------------- EKA2 Process/Thread Entry ---------------- */

TInt E32Main() {
    int argc = 0;
    char **argv = NULL;
    char **envp = NULL;
    __crt0(argc, argv, envp);
    return EikStart::RunApplication(NewApplication);
}
