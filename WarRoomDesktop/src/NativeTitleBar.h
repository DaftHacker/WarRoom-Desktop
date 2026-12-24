#pragma once
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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

    struct Palette
    {
        DWORD version=2;
        std::array<COLORREF,7> colors{RGB(3,6,16),RGB(220,233,255),RGB(93,238,227),RGB(26,44,69),
            RGB(8,14,27),RGB(12,21,38),RGB(130,152,185)};
        DWORD mode=1; // 0: legacy derived, 1: Classic, 2: themed
        bool Valid()const
        {
            return version==2&&mode<=2&&std::all_of(colors.begin(),colors.end(),[](COLORREF c){return c<=0x00ffffffu;});
        }
        void Derive()
        {
            mode=0;colors[4]=Mix(colors[0],colors[1],5);colors[5]=Mix(colors[0],colors[1],9);
            colors[6]=Mix(colors[0],colors[1],65);
        }
        bool Load()
        {
            Palette value;DWORD size=sizeof(value);
            const auto result=RegGetValueW(HKEY_CURRENT_USER,L"Software\\WarRoomDesktop",L"ThemePalette",RRF_RT_REG_BINARY,
                nullptr,&value,&size);
            if(result==ERROR_SUCCESS&&size==sizeof(value)&&value.Valid()){*this=value;return true;}
            struct Legacy{DWORD version;std::array<COLORREF,4> colors;};
            Legacy old{};size=sizeof(old);
            if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\WarRoomDesktop",L"ThemePalette",RRF_RT_REG_BINARY,
                nullptr,&old,&size)!=ERROR_SUCCESS||size!=sizeof(old)||old.version!=1||
                !std::all_of(old.colors.begin(),old.colors.end(),[](COLORREF c){return c<=0x00ffffffu;}))return false;
            std::copy(old.colors.begin(),old.colors.end(),colors.begin());Derive();Save();return true;
        }
        void Save()const
        {
            if(Valid())RegSetKeyValueW(HKEY_CURRENT_USER,L"Software\\WarRoomDesktop",L"ThemePalette",
                REG_BINARY,this,sizeof(*this));
        }
    };
    inline std::wstring HexColor(COLORREF color)
    {
        constexpr wchar_t digits[]=L"0123456789abcdef";
        std::wstring result=L"#000000";
        const BYTE channels[]={GetRValue(color),GetGValue(color),GetBValue(color)};
        for(int i=0;i<3;++i){result[1+i*2]=digits[channels[i]>>4];result[2+i*2]=digits[channels[i]&15];}
        return result;
    }

    class Bar
    {
    public:
        UINT Dpi()const {return owner_?GetDpiForWindow(owner_):96;}
        int CaptionHeight()const{return Scale(40,Dpi());}
        int Height()const{return CaptionHeight()+topInset_;}
        int ButtonStripWidth(const RECT& client)const{return static_cast<int>(std::min(static_cast<LONG>(Scale(126,Dpi())),std::max(0L,client.right-2*sideInset_)));}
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

        void Raise()const
        {
            for(HWND button:buttons_)if(button&&IsWindowVisible(button))
                SetWindowPos(button,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        }

        void Layout()
        {
            if(!owner_)return;
            RECT rect{};GetClientRect(owner_,&rect);
            const int groupWidth=ButtonStripWidth(rect);
            const LONG top=std::min(rect.bottom,static_cast<LONG>(topInset_));
            const int height=static_cast<int>(std::max(0L,std::min(rect.bottom-top,static_cast<LONG>(CaptionHeight()))));
            // Round shared boundaries instead of three independently
            // rounded widths; 125% DPI then matches CSS's 126px group.
            for(int i=0;i<3;++i)if(buttons_[i])
            {
                const int offset=MulDiv(groupWidth,3-i,3),next=MulDiv(groupWidth,2-i,3);
                SetWindowPos(buttons_[i],nullptr,rect.right-sideInset_-offset,top,
                    offset-next,height,SWP_NOZORDER|SWP_NOACTIVATE);
            }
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
            return pt.y>=topInset_&&pt.y<Height()&&pt.x>=client.right-sideInset_-ButtonStripWidth(client)&&pt.x<client.right-sideInset_;
        }

        bool ApplyTheme(const std::vector<std::wstring>& fields)
        {
            if(fields.size()<5||fields[0]!=L"WR_NATIVE_BROWSER/1")return false;
            const bool connection=fields[1]==L"theme_connection";
            if(connection?fields.size()!=10:(fields[1]!=L"theme"||(fields.size()!=5&&fields.size()!=6)))return false;
            Palette next=palette_;
            const size_t end=connection?9:fields.size();
            for(size_t i=2;i<end;++i)if(!ParseColor(fields[i],next.colors[i-2]))return false;
            if(connection)
            {
                if(fields[9]!=L"classic"&&fields[9]!=L"themed")return false;
                next.mode=fields[9]==L"classic"?1:2;
            }
            else
            {
                if(fields.size()==5)next.colors[3]=Mix(next.colors[0],next.colors[1],14);
                if(!std::equal(next.colors.begin(),next.colors.begin()+4,palette_.colors.begin()))next.Derive();
            }
            if(!cachedPalette_||next.colors!=palette_.colors||next.mode!=palette_.mode)
            {
                palette_=next;cachedPalette_=true;palette_.Save();Redraw();
            }
            return true;
        }
        void LoadTheme(){cachedPalette_=palette_.Load();}
        const Palette& Theme()const{return palette_;}
        bool HasCachedTheme()const{return cachedPalette_;}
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
        COLORREF FrameAccent()const{return Accent();}

        void Paint(HDC dc,const RECT& client)
        {
            // Continuous app background; only the caption controls are drawn.
            Fill(dc,client,Background());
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
                else if(close){bg=RGB(196,43,28);fg=RGB(255,255,255);}
                else bg=Mix(bg,fg,13);
            }
            // Match the connected and offline HTML SVGs exactly: a 16-unit
            // viewBox rendered at 12 CSS px, with 1.3-unit square-cap strokes.
            // Supersampled union coverage gives antialiasing without GDI's
            // chunky integer-sized lines or double-painted intersections.
            struct Stroke {float x1,y1,ux,uy,length;};
            std::array<Stroke,8> strokes{};
            size_t strokeCount=0;
            auto add=[&](float x1,float y1,float x2,float y2){
                const float dx=x2-x1,dy=y2-y1,length=std::sqrt(dx*dx+dy*dy);
                strokes[strokeCount++]={x1,y1,dx/length,dy/length,length};};
            auto rectangle=[&](float x1,float y1,float x2,float y2){
                add(x1,y1,x2,y1);add(x2,y1,x2,y2);add(x2,y2,x1,y2);add(x1,y2,x1,y1);};
            if(item->CtlID==MinimizeId)add(2,8,14,8); // M2 8h12
            else if(close){add(3,3,13,13);add(13,3,3,13);}
            else if(IsZoomed(owner_))
            {
                // M5 4V2.5h8.5V11H12M2.5 5.5H10.5V13.5H2.5z
                add(5,4,5,2.5f);add(5,2.5f,13.5f,2.5f);
                add(13.5f,2.5f,13.5f,11);add(13.5f,11,12,11);
                rectangle(2.5f,5.5f,10.5f,13.5f);
            }
            else rectangle(2.5f,2.5f,13.5f,13.5f);
            const int width=item->rcItem.right-item->rcItem.left,height=item->rcItem.bottom-item->rcItem.top;
            if(width<=0||height<=0)return true;
            const float scale=(Dpi()?Dpi():96)/96.0f;
            const float glyph=std::min({12.0f*scale,static_cast<float>(width),static_cast<float>(height)});
            const float unit=glyph/16.0f,left=(width-glyph)/2.0f,top=(height-glyph)/2.0f;
            constexpr float halfStroke=.65f;
            auto covered=[&](float x,float y){
                for(size_t i=0;i<strokeCount;++i)
                {
                    const auto& segment=strokes[i];
                    const float px=x-segment.x1,py=y-segment.y1;
                    const float along=px*segment.ux+py*segment.uy;
                    const float across=px*segment.uy-py*segment.ux;
                    if(along>=-halfStroke&&along<=segment.length+halfStroke&&std::abs(across)<=halfStroke)return true;
                }
                return false;
            };
            auto pixel=[](COLORREF color){return (static_cast<std::uint32_t>(GetRValue(color))<<16)|
                (static_cast<std::uint32_t>(GetGValue(color))<<8)|GetBValue(color);};
            std::vector<std::uint32_t> frame(static_cast<size_t>(width)*height,pixel(bg));
            constexpr int samples=8;
            const int x0=std::max(0,static_cast<int>(std::floor(left)));
            const int y0=std::max(0,static_cast<int>(std::floor(top)));
            const int x1=std::min(width,static_cast<int>(std::ceil(left+glyph)));
            const int y1=std::min(height,static_cast<int>(std::ceil(top+glyph)));
            for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)
            {
                int hits=0;
                for(int sy=0;sy<samples;++sy)for(int sx=0;sx<samples;++sx)
                    if(covered((x+(sx+.5f)/samples-left)/unit,(y+(sy+.5f)/samples-top)/unit))++hits;
                if(hits)frame[static_cast<size_t>(y)*width+x]=pixel(Mix(bg,fg,static_cast<unsigned>((hits*100+32)/64)));
            }
            // Same inset outline as :focus-visible. Keep native keyboard
            // accessibility and obey Windows' current focus-cue preference.
            if((item->itemState&ODS_FOCUS)&&!(item->itemState&ODS_NOFOCUSRECT)&&
               !(SendMessageW(item->hwndItem,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS))
            {
                const int inset=std::max(1,Scale(1,Dpi())),thickness=std::max(1,Scale(1,Dpi()));
                const auto color=pixel(Accent());
                for(int y=inset;y<height-inset;++y)for(int x=inset;x<width-inset;++x)
                    if(x<inset+thickness||x>=width-inset-thickness||y<inset+thickness||y>=height-inset-thickness)
                        frame[static_cast<size_t>(y)*width+x]=color;
            }
            BITMAPINFO bitmap{};
            bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            bitmap.bmiHeader.biWidth=width;bitmap.bmiHeader.biHeight=-height;
            bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
            SetDIBitsToDevice(item->hDC,item->rcItem.left,item->rcItem.top,width,height,0,0,0,height,
                frame.data(),&bitmap,DIB_RGB_COLORS);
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
        COLORREF Background()const{return HighContrast()?GetSysColor(COLOR_WINDOW):palette_.colors[0];}
        COLORREF Foreground()const{return HighContrast()?GetSysColor(COLOR_WINDOWTEXT):palette_.colors[1];}
        COLORREF Accent()const{return HighContrast()?GetSysColor(COLOR_HIGHLIGHT):palette_.colors[2];}

        static LRESULT CALLBACK ButtonProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data)
        {
            auto* bar=reinterpret_cast<Bar*>(data);
            if(msg==WM_ERASEBKGND)return 1; // owner-drawn button paints its entire opaque bitmap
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
        Palette palette_{};bool cachedPalette_=false;
    };
}
