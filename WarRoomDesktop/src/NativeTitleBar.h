#pragma once
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")

namespace desktop_title
{
    inline constexpr UINT MinimizeId=40001,MaximizeId=40002,CloseId=40003;
    inline int Scale(int pixels,UINT dpi){return MulDiv(pixels,dpi?dpi:96,96);}
    inline bool ParseColor(const std::wstring& input,COLORREF& output)
    {
        if(input.size()!=7||input[0]!=L'#')return false;
        unsigned value=0;
        for(size_t i=1;i<input.size();++i)
        {
            const wchar_t c=input[i];
            unsigned digit;
            if(c>=L'0'&&c<=L'9')digit=c-L'0';
            else if(c>=L'a'&&c<=L'f')digit=c-L'a'+10;
            else if(c>=L'A'&&c<=L'F')digit=c-L'A'+10;
            else return false;
            value=(value<<4)|digit;
        }
        output=RGB((value>>16)&255,(value>>8)&255,value&255);return true;
    }
    inline COLORREF Mix(COLORREF a,COLORREF b,unsigned amount)
    {
        return RGB((GetRValue(a)*(100-amount)+GetRValue(b)*amount)/100,
                   (GetGValue(a)*(100-amount)+GetGValue(b)*amount)/100,
                   (GetBValue(a)*(100-amount)+GetBValue(b)*amount)/100);
    }
    inline void Fill(HDC dc,const RECT& rect,COLORREF color)
    {
        HBRUSH brush=CreateSolidBrush(color);
        if(brush){FillRect(dc,&rect,brush);DeleteObject(brush);}
    }

    class Bar
    {
    public:
        UINT Dpi()const {return owner_?GetDpiForWindow(owner_):96;}
        int CaptionHeight()const{return Scale(36,Dpi());}
        int Height()const{return CaptionHeight()+topInset_;}
        int ButtonWidth(const RECT& client)const{return static_cast<int>(std::min(static_cast<LONG>(Scale(46,Dpi())),std::max(0L,client.right-2*sideInset_)/3));}
        void SetFrameInsets(int side,int top){sideInset_=std::max(0,side);topInset_=std::max(0,top);}

        void Install(HWND owner)
        {
            owner_=owner;
            const wchar_t* names[]={L"Minimize",L"Maximize",L"Close"};
            const UINT ids[]={MinimizeId,MaximizeId,CloseId};
            for(int i=0;i<3;++i)
            {
                buttons_[i]=CreateWindowExW(0,L"BUTTON",names[i],
                    WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_CLIPSIBLINGS|BS_OWNERDRAW,
                    0,0,0,0,owner_,reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ids[i])),
                    GetModuleHandleW(nullptr),nullptr);
                if(buttons_[i])SetWindowSubclass(buttons_[i],ButtonProc,1,reinterpret_cast<DWORD_PTR>(this));
            }
            Layout();
        }

        void SetVisible(bool visible)
        {
            for(HWND button:buttons_)if(button)ShowWindow(button,visible?SW_SHOWNA:SW_HIDE);
            if(visible)Layout();
        }

        void Layout()
        {
            if(!owner_)return;
            RECT rect{};GetClientRect(owner_,&rect);
            const int width=ButtonWidth(rect);
            const LONG top=std::min(rect.bottom,static_cast<LONG>(topInset_));
            const int height=static_cast<int>(std::max(0L,std::min(rect.bottom-top,static_cast<LONG>(CaptionHeight()))));
            for(int i=0;i<3;++i)if(buttons_[i])
                SetWindowPos(buttons_[i],nullptr,std::max(static_cast<LONG>(sideInset_),rect.right-sideInset_-(3-i)*width),
                    top,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
            if(buttons_[1])
            {
                const wchar_t* name=IsZoomed(owner_)?L"Restore":L"Maximize";
                wchar_t current[16]{};GetWindowTextW(buttons_[1],current,16);
                if(std::wstring(current)!=name)SetWindowTextW(buttons_[1],name);
            }
            Redraw();
        }

        bool IsButtonPoint(POINT pt)const
        {
            if(!owner_)return false;
            RECT client{};GetClientRect(owner_,&client);
            return pt.y>=topInset_&&pt.y<Height()&&pt.x>=client.right-sideInset_-3*ButtonWidth(client)&&pt.x<client.right-sideInset_;
        }

        bool ApplyTheme(const std::vector<std::wstring>& fields)
        {
            COLORREF bg,fg,accent,line;
            if((fields.size()!=5&&fields.size()!=6)||fields[0]!=L"WR_NATIVE_BROWSER/1"||fields[1]!=L"theme"||
               !ParseColor(fields[2],bg)||!ParseColor(fields[3],fg)||!ParseColor(fields[4],accent))return false;
            line=Mix(bg,fg,14);
            if(fields.size()==6&&!ParseColor(fields[5],line))return false;
            if(bg!=background_||fg!=text_||accent!=accent_||line!=line_)
            {background_=bg;text_=fg;accent_=accent;line_=line;Redraw();}
            return true;
        }
        void DefaultTheme()
        {
            background_=RGB(7,12,21);text_=RGB(242,247,255);accent_=RGB(88,170,255);line_=RGB(37,48,62);Redraw();
        }

        void Redraw()const
        {
            if(!owner_)return;
            // The frame margins are also client-painted. A theme change must
            // update all exposed parent regions (children stay clipped).
            InvalidateRect(owner_,nullptr,FALSE);
            for(HWND button:buttons_)if(button)InvalidateRect(button,nullptr,FALSE);
        }

        COLORREF FrameBackground()const{return Background();}
        COLORREF FrameText()const{return Foreground();}

        void Paint(HDC dc,const RECT& client)
        {
            const COLORREF bg=Background(),fg=Foreground();
            Fill(dc,client,bg);
            RECT bar=client;bar.bottom=std::min(client.bottom,static_cast<LONG>(Height()));
            RECT separator{bar.left,std::max(bar.top,bar.bottom-1),bar.right,bar.bottom};
            Fill(dc,separator,HighContrast()?GetSysColor(COLOR_WINDOWTEXT):line_);
            const int size=Scale(18,Dpi()),x=sideInset_+Scale(12,Dpi());
            HICON icon=reinterpret_cast<HICON>(GetClassLongPtrW(owner_,GCLP_HICONSM));
            if(!icon)icon=reinterpret_cast<HICON>(GetClassLongPtrW(owner_,GCLP_HICON));
            if(icon&&bar.bottom-topInset_>=size)DrawIconEx(dc,x,topInset_+(CaptionHeight()-size)/2,icon,size,size,0,nullptr,DI_NORMAL);
            RECT title{x+(icon?size+Scale(8,Dpi()):0),topInset_,
                       std::max(0L,client.right-sideInset_-3*ButtonWidth(client)-Scale(8,Dpi())),bar.bottom};
            if(title.right<=title.left)return;
            HFONT font=CreateFontW(-Scale(14,Dpi()),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,
                       DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                       DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
            const auto old=font?SelectObject(dc,font):nullptr;
            SetBkMode(dc,TRANSPARENT);SetTextColor(dc,fg);
            DrawTextW(dc,L"WarRoom",-1,&title,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
            if(font){SelectObject(dc,old);DeleteObject(font);}
        }

        bool Draw(const DRAWITEMSTRUCT* item)const
        {
            if(!item||item->CtlType!=ODT_BUTTON||item->CtlID<MinimizeId||item->CtlID>CloseId)return false;
            const bool hover=hover_==item->hwndItem,pressed=(item->itemState&ODS_SELECTED)!=0;
            const bool close=item->CtlID==CloseId;
            const bool highlighted=hover||pressed;
            COLORREF bg=Background(),fg=Foreground();
            if(highlighted)
            {
                if(HighContrast()){bg=GetSysColor(COLOR_HIGHLIGHT);fg=GetSysColor(COLOR_HIGHLIGHTTEXT);}
                else if(close){bg=pressed?RGB(166,28,40):RGB(196,43,55);fg=RGB(255,255,255);}
                else bg=Mix(bg,Accent(),pressed?35:20);
            }
            Fill(item->hDC,item->rcItem,bg);
            const int x=(item->rcItem.left+item->rcItem.right)/2;
            const int y=(item->rcItem.top+item->rcItem.bottom)/2;
            const int d=std::max(4,Scale(5,Dpi())),offset=std::max(2,Scale(3,Dpi()));
            HPEN pen=CreatePen(PS_SOLID,std::max(1,Scale(1,Dpi())),fg);
            if(pen)
            {
                const auto oldPen=SelectObject(item->hDC,pen);
                const auto oldBrush=SelectObject(item->hDC,GetStockObject(NULL_BRUSH));
                auto line=[&](int x1,int y1,int x2,int y2){
                    MoveToEx(item->hDC,x1,y1,nullptr);LineTo(item->hDC,x2,y2);};
                if(item->CtlID==MinimizeId)line(x-d,y+offset,x+d+1,y+offset);
                else if(close){line(x-d,y-d,x+d+1,y+d+1);line(x+d,y-d,x-d-1,y+d+1);}
                else if(IsZoomed(owner_))
                {
                    line(x-d+offset,y-d-offset,x+d+offset,y-d-offset);
                    line(x+d+offset,y-d-offset,x+d+offset,y+d-offset+1);
                    Rectangle(item->hDC,x-d,y-d,x+d+1,y+d+1);
                }
                else Rectangle(item->hDC,x-d,y-d,x+d+1,y+d+1);
                SelectObject(item->hDC,oldBrush);SelectObject(item->hDC,oldPen);DeleteObject(pen);
            }
            if(item->itemState&ODS_FOCUS)
            {
                RECT focus=item->rcItem;InflateRect(&focus,-Scale(3,Dpi()),-Scale(3,Dpi()));
                HBRUSH brush=CreateSolidBrush(close&&highlighted?fg:Accent());
                if(brush){FrameRect(item->hDC,&focus,brush);DeleteObject(brush);}
            }
            return true;
        }

        bool Command(WPARAM value)
        {
            if(HIWORD(value)!=BN_CLICKED)return false;
            switch(LOWORD(value))
            {
                case MinimizeId:SendMessageW(owner_,WM_SYSCOMMAND,SC_MINIMIZE,0);return true;
                case MaximizeId:SendMessageW(owner_,WM_SYSCOMMAND,IsZoomed(owner_)?SC_RESTORE:SC_MAXIMIZE,0);return true;
                case CloseId:SendMessageW(owner_,WM_SYSCOMMAND,SC_CLOSE,0);return true;
                default:return false;
            }
        }

    private:
        static bool HighContrast()
        {
            HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
            return SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0)
                    &&(contrast.dwFlags&HCF_HIGHCONTRASTON);
        }
        COLORREF Background()const{return HighContrast()?GetSysColor(COLOR_WINDOW):background_;}
        COLORREF Foreground()const{return HighContrast()?GetSysColor(COLOR_WINDOWTEXT):text_;}
        COLORREF Accent()const{return HighContrast()?GetSysColor(COLOR_HIGHLIGHT):accent_;}

        static LRESULT CALLBACK ButtonProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data)
        {
            auto* bar=reinterpret_cast<Bar*>(data);
            if(msg==WM_MOUSEMOVE&&bar->hover_!=hwnd)
            {
                if(bar->hover_)InvalidateRect(bar->hover_,nullptr,FALSE);
                bar->hover_=hwnd;InvalidateRect(hwnd,nullptr,FALSE);
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),TME_LEAVE,hwnd,0};
                TrackMouseEvent(&tracking);
            }
            else if(msg==WM_MOUSELEAVE)
            {
                if(bar->hover_==hwnd)bar->hover_=nullptr;
                InvalidateRect(hwnd,nullptr,FALSE);
            }
            else if(msg==WM_SETFOCUS||msg==WM_KILLFOCUS)InvalidateRect(hwnd,nullptr,FALSE);
            else if(msg==WM_NCDESTROY){if(bar->hover_==hwnd)bar->hover_=nullptr;RemoveWindowSubclass(hwnd,ButtonProc,id);}
            return DefSubclassProc(hwnd,msg,w,l);
        }

        int sideInset_=0,topInset_=0;
        HWND owner_=nullptr,hover_=nullptr;
        HWND buttons_[3]{};
        COLORREF background_=RGB(7,12,21),text_=RGB(242,247,255),accent_=RGB(88,170,255),line_=RGB(37,48,62);
    };
}
