#pragma once

namespace startup_connection
{
    // PageUnavailable is a local presentation state, not a health response.
    enum class State { Offline, Starting, Ready, PageUnavailable };
    enum class Action { ShowOffline, ShowSpinner, OpenWebUi, ShowPageUnavailable };

    // A small independent policy so startup transitions can be tested
    // without WinHTTP, a WebView, a local server, or a Windows message loop.
    class ReconnectPolicy
    {
    public:
        constexpr Action Observe(State health)
        {
            if(health==State::Ready||health==State::Starting)
            {
                healthySeen_=true;
                failedProbes_=0;
                if(health==State::Starting)
                {
                    failedNavigations_=0;
                    return Action::ShowSpinner;
                }
                return Action::OpenWebUi;
            }
            if(healthySeen_&&failedProbes_<2)++failedProbes_;
            if(healthySeen_&&failedProbes_<2)return Action::ShowSpinner;
            // A genuine outage starts a new navigation recovery sequence.
            failedNavigations_=0;
            return Action::ShowOffline;
        }

        constexpr Action NavigationFailed()
        {
            // A local navigation follows a ready health result, or an
            // already-loaded WebUI. This is not itself a failed health probe.
            healthySeen_=true;
            if(failedNavigations_<3)++failedNavigations_;
            return failedNavigations_>=2?Action::ShowPageUnavailable:Action::ShowSpinner;
        }

        constexpr void NavigationSucceeded()
        {
            healthySeen_=true;failedProbes_=0;failedNavigations_=0;
        }

        constexpr unsigned DelayMs()const
        {
            return failedNavigations_>=3?12000u:(failedNavigations_>=2?6000u:1500u);
        }

    private:
        bool healthySeen_=false;
        unsigned failedProbes_=0,failedNavigations_=0;
    };
}
