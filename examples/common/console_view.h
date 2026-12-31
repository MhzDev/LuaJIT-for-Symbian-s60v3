#ifndef LJ_EXAMPLES_COMMON_CONSOLE_VIEW_H
#define LJ_EXAMPLES_COMMON_CONSOLE_VIEW_H

#include <coecntrl.h>
#include <eikenv.h>
#include <gdi.h>
#include <string.h>

static const TInt KConsoleMaxLines = 192;
static const TInt KConsoleLineLen  = 80;

enum TConsoleColor {
    COL_WHITE = 0,
    COL_GREEN = 1,
    COL_RED   = 2,
    COL_CYAN  = 3,
    COL_MUTED = 4
};

static inline const CFont *SelectConsoleFont() {
    const CFont *font = CEikonEnv::Static()->AnnotationFont();
    if (!font) font = CEikonEnv::Static()->DenseFont();
    if (!font) font = CEikonEnv::Static()->NormalFont();
    return font;
}

static inline void AppendAscii(TDes &aDst, const char *aText, TInt aMaxLen = -1) {
    if (!aText) return;
    TInt limit = (aMaxLen >= 0) ? aMaxLen : aDst.MaxLength();
    if (limit > aDst.MaxLength()) limit = aDst.MaxLength();
    for (const char *s = aText; *s && aDst.Length() < limit; ++s) {
        aDst.Append((TUint16)(unsigned char)*s);
    }
}

static inline void AppendAsciiN(TDes &aDst, const char *aText, TInt aLen) {
    if (!aText || aLen <= 0) return;
    TInt limit = aDst.MaxLength();
    for (TInt i = 0; i < aLen && aDst.Length() < limit; ++i) {
        aDst.Append((TUint16)(unsigned char)aText[i]);
    }
}

static inline TRgb ConsoleColorRgb(TInt aColor, TBool aDarkTheme) {
    if (aDarkTheme) {
        switch (aColor) {
            case COL_GREEN: return TRgb(100, 240, 140);
            case COL_RED:   return TRgb(255, 100, 100);
            case COL_CYAN:  return TRgb(90, 220, 255);
            case COL_MUTED: return TRgb(145, 155, 175);
            default:        return TRgb(235, 240, 248);
        }
    }
    switch (aColor) {
        case COL_GREEN: return TRgb(80, 240, 120);
        case COL_RED:   return TRgb(255, 90, 90);
        case COL_CYAN:  return TRgb(80, 220, 255);
        case COL_MUTED: return TRgb(160, 165, 175);
        default:        return KRgbWhite;
    }
}

class CLuaConsoleViewBase : public CCoeControl {
public:
    CLuaConsoleViewBase() : iCount(0), iScroll(0) {}

    void ConstructL() {
        CreateWindowL();
        SetExtentToWholeScreen();
        ActivateL();
    }

    void Clear() {
        iCount = 0;
        iScroll = 0;
        DrawNow();
    }

    void Scroll(TInt aDelta) {
        TInt vis = VisibleLines();
        TInt maxScroll = (iCount > vis) ? (iCount - vis) : 0;
        iScroll += aDelta;
        if (iScroll < 0) iScroll = 0;
        if (iScroll > maxScroll) iScroll = maxScroll;
        DrawNow();
    }

    void ScrollToBottom() {
        TInt vis = VisibleLines();
        iScroll = (iCount > vis) ? (iCount - vis) : 0;
    }

protected:
    static const CFont *SelectFont() {
        return SelectConsoleFont();
    }

    TInt LineHeight() const {
        const CFont *font = SelectFont();
        return font ? (font->HeightInPixels() + 2) : 14;
    }

    virtual TInt VisibleLines() const {
        TInt lh = LineHeight();
        TInt h = Rect().Height() - 4;
        return (h > lh) ? (h / lh) : 1;
    }

    void PushRawLine(const char *aLine, TInt aColor) {
        if (iCount >= KConsoleMaxLines) {
            for (TInt i = 1; i < KConsoleMaxLines; ++i) {
                memcpy(iLines[i - 1], iLines[i], KConsoleLineLen);
                iColors[i - 1] = iColors[i];
            }
            iCount = KConsoleMaxLines - 1;
        }
        strncpy(iLines[iCount], aLine ? aLine : "", KConsoleLineLen - 1);
        iLines[iCount][KConsoleLineLen - 1] = '\0';
        iColors[iCount] = aColor;
        ++iCount;
    }

    void DrawLines(CWindowGc &aGc, const CFont *aFont, TInt aLeft,
                   TInt aBaseline, TInt aMaxBottom, TBool aDarkTheme) const {
        TInt lh = LineHeight();
        TBuf<KConsoleLineLen> ubuf;
        for (TInt i = iScroll; i < iCount; ++i) {
            TInt y = aBaseline + (i - iScroll) * lh;
            if (y - aFont->AscentInPixels() >= aMaxBottom) break;
            aGc.SetPenColor(ConsoleColorRgb(iColors[i], aDarkTheme));
            ubuf.Zero();
            AppendAscii(ubuf, iLines[i], KConsoleLineLen - 1);
            aGc.DrawText(ubuf, TPoint(aLeft, y));
        }
    }

    char iLines[KConsoleMaxLines][KConsoleLineLen];
    TInt iColors[KConsoleMaxLines];
    TInt iCount;
    TInt iScroll;
};

#endif
