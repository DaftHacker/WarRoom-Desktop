#pragma once
#include <windows.h>
#include <windowsx.h>
#include <array>
#include <algorithm>

namespace desktop_resize
{
    // A tiny nonzero opacity is intentional: alpha zero or transparent
    // layered windows allow mouse input to pass through (Win32 hit testing).
    // No visible frame space is reserved for these local child hit zones.
    inline constexpr UINT kFallbackMessage=WM_APP+44;
    inline constexpr wchar_t kClass[]=L"WarRoomResizeHitZone";
    inline int Thickness(UINT dpi){return std::max(4,MulDiv(5,dpi?dpi:96,96));}

    class Zones
    {
    public:
        bool Available()const{return ready_;}
        bool IsZone(HWND hwnd)const
        {return hwnd&&std::find(windows_.begin(),windows_.end(),hwnd)!=windows_.end();}

        void Install(HWND owner)
        {
            owner_=owner;
            WNDCLASSW windowClass{};
            windowClass.lpfnWndProc=WindowProc;
            windowClass.hInstance=GetModuleHandleW(nullptr);
            windowClass.hbrBackground=static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            windowClass.lpszClassName=kClass;
            if(!RegisterClassW(&windowClass)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
            constexpr int hits[]={HTTOPLEFT,HTTOPLEFT,HTTOP,HTTOPRIGHT,HTTOPRIGHT,HTLEFT,HTRIGHT,HTBOTTOMLEFT,HTBOTTOMLEFT,HTBOTTOM,HTBOTTOMRIGHT,HTBOTTOMRIGHT};
            for(size_t i=0;i<windows_.size();++i)
            {
                windows_[i]=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOPARENTNOTIFY,kClass,nullptr,
                    WS_CHILD|WS_CLIPSIBLINGS,0,0,0,0,owner_,nullptr,windowClass.hInstance,
                    reinterpret_cast<LPVOID>(static_cast<INT_PTR>(hits[i])));
                if(!windows_[i]||!SetLayeredWindowAttributes(windows_[i],0,1,LWA_ALPHA))
                {Shutdown();return;}
            }
            ready_=true;
        }

        void Shutdown()
        {
            ready_=visible_=false;
            for(auto& window:windows_){if(window&&IsWindow(window))DestroyWindow(window);window=nullptr;}
        }

        void Layout(const RECT& client,UINT dpi,bool show)
        {
            if(!ready_)return;
            if(!show||client.right<=0||client.bottom<=0)
            {
                if(visible_)for(auto window:windows_)ShowWindow(window,SW_HIDE);
                visible_=false;return;
            }
            const LONG width=client.right,height=client.bottom;
            const LONG x=std::min(width/2,static_cast<LONG>(Thickness(dpi)));
            const LONG y=std::min(height/2,static_cast<LONG>(Thickness(dpi)));
            const LONG cx=std::min(width/2,static_cast<LONG>(std::max(Thickness(dpi),MulDiv(10,dpi?dpi:96,96))));
            const LONG cy=std::min(height/2,static_cast<LONG>(std::max(Thickness(dpi),MulDiv(10,dpi?dpi:96,96))));
            // Corner zones are L shapes split into two strips. No corner
            // rectangle intrudes beyond the same narrow perimeter band.
            const std::array<RECT,12> zones{{
                {0,0,cx,y},{0,y,x,cy},{cx,0,width-cx,y},
                {width-cx,0,width,y},{width-x,y,width,cy},
                {0,cy,x,height-cy},{width-x,cy,width,height-cy},
                {0,height-cy,x,height-y},{0,height-y,cx,height},
                {cx,height-y,width-cx,height},
                {width-x,height-cy,width,height-y},{width-cx,height-y,width,height}
            }};
            for(size_t i=0;i<windows_.size();++i)
            {
                const auto& r=zones[i];
                if(!SetWindowPos(windows_[i],HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,
                                 SWP_NOACTIVATE|SWP_SHOWWINDOW))
                {Shutdown();return;}
            }
            visible_=true;
        }

        bool Raise()
        {
            if(!ready_||!visible_)return true;
            // Don't churn sibling z-order when the zones already lead it.
            size_t leading=0;
            for(HWND child=GetWindow(owner_,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
            {
                if(!IsWindowVisible(child))continue;
                if(!IsZone(child))break;
                ++leading;
            }
            if(leading==windows_.size())return true;
            for(HWND zone:windows_)
                if(!SetWindowPos(zone,HWND_TOP,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE))
                {Shutdown();return false;}
            return true;
        }

    private:
        static LPCWSTR CursorFor(int hit)
        {
            switch(hit){
                case HTLEFT:case HTRIGHT:return IDC_SIZEWE;
                case HTTOP:case HTBOTTOM:return IDC_SIZENS;
                case HTTOPLEFT:case HTBOTTOMRIGHT:return IDC_SIZENWSE;
                default:return IDC_SIZENESW;
            }
        }
        static LRESULT CALLBACK WindowProc(HWND window,UINT msg,WPARAM w,LPARAM l)
        {
            if(msg==WM_NCCREATE)
            {
                const auto* create=reinterpret_cast<const CREATESTRUCTW*>(l);
                SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            }
            const int hit=static_cast<int>(GetWindowLongPtrW(window,GWLP_USERDATA));
            switch(msg)
            {
                case WM_PAINT:
                {
                    PAINTSTRUCT paint{};HDC dc=BeginPaint(window,&paint);
                    FillRect(dc,&paint.rcPaint,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                    EndPaint(window,&paint);return 0;
                }
                case WM_NCHITTEST:return HTCLIENT;
                case WM_SETCURSOR:SetCursor(LoadCursorW(nullptr,CursorFor(hit)));return TRUE;
                case WM_LBUTTONDOWN:
                {
                    HWND owner=GetParent(window);
                    if(owner&&!IsZoomed(owner))
                    {
                        POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                        ClientToScreen(window,&point);
                        ReleaseCapture();
                        // Use the normal Win32 system sizing loop and its
                        // hit code; never emulate dragging with page events.
                        SendMessageW(owner,WM_NCLBUTTONDOWN,hit,MAKELPARAM(point.x,point.y));
                    }
                    return 0;
                }
                default:return DefWindowProcW(window,msg,w,l);
            }
        }

        HWND owner_=nullptr;
        std::array<HWND,12> windows_{};
        bool ready_=false,visible_=false;
    };
}
