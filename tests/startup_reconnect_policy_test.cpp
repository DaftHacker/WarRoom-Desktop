#include "../WarRoomDesktop/src/StartupReconnectPolicy.h"
#include <cassert>
#include <iostream>
using startup_connection::Action;
using startup_connection::ReconnectPolicy;
using startup_connection::State;

constexpr bool initialOutageAndRecovery()
{
    ReconnectPolicy p;
    return p.Observe(State::Offline)==Action::ShowOffline&&
        p.Observe(State::Offline)==Action::ShowOffline&&
        p.Observe(State::Starting)==Action::ShowSpinner&&
        p.Observe(State::Starting)==Action::ShowSpinner&&
        p.Observe(State::Ready)==Action::OpenWebUi;
}
constexpr bool transientAndGenuineOutage()
{
    ReconnectPolicy p;
    return p.Observe(State::Starting)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowSpinner&&
        p.Observe(State::Starting)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowOffline&&
        p.Observe(State::Offline)==Action::ShowOffline&&
        p.Observe(State::Ready)==Action::OpenWebUi;
}
constexpr bool navigationFailureRecovery()
{
    ReconnectPolicy p;
    if(p.Observe(State::Ready)!=Action::OpenWebUi||
       p.NavigationFailed()!=Action::ShowSpinner||p.DelayMs()!=1500||
       p.Observe(State::Ready)!=Action::OpenWebUi||
       p.NavigationFailed()!=Action::ShowPageUnavailable||p.DelayMs()!=6000||
       p.Observe(State::Ready)!=Action::OpenWebUi||
       p.NavigationFailed()!=Action::ShowPageUnavailable||p.DelayMs()!=12000)return false;
    p.NavigationSucceeded();
    return p.DelayMs()==1500&&p.NavigationFailed()==Action::ShowSpinner;
}
constexpr bool confirmedHealthOutageAfterPageFailure()
{
    ReconnectPolicy p;
    return p.Observe(State::Ready)==Action::OpenWebUi&&
        p.NavigationFailed()==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowOffline&&
        p.DelayMs()==1500&&p.Observe(State::Ready)==Action::OpenWebUi&&
        p.NavigationFailed()==Action::ShowSpinner;
}
constexpr bool successfulNavigationResetsHealth()
{
    ReconnectPolicy p;
    if(p.Observe(State::Ready)!=Action::OpenWebUi||p.Observe(State::Offline)!=Action::ShowSpinner)return false;
    p.NavigationSucceeded();
    return p.Observe(State::Offline)==Action::ShowSpinner&&p.Observe(State::Offline)==Action::ShowOffline;
}
constexpr bool readyHealthResetsMisses()
{
    ReconnectPolicy p;
    return p.Observe(State::Starting)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowSpinner&&
        p.Observe(State::Ready)==Action::OpenWebUi&&
        p.Observe(State::Offline)==Action::ShowSpinner&&
        p.Observe(State::Offline)==Action::ShowOffline;
}
static_assert(readyHealthResetsMisses(),"ready health resets prior failed probes");
static_assert(initialOutageAndRecovery(),"initial offline screen; no intermediate HTML loading page");
static_assert(transientAndGenuineOutage(),"two failed checks after healthy startup, reset on healthy result");
static_assert(navigationFailureRecovery(),"transient navigation failure, persistent failure backoff, successful reset");
static_assert(confirmedHealthOutageAfterPageFailure(),"page failure is not a failed health probe");
static_assert(successfulNavigationResetsHealth(),"successful navigation resets health failure count");

int main()
{
    assert(readyHealthResetsMisses());
    assert(initialOutageAndRecovery());
    assert(transientAndGenuineOutage());
    assert(navigationFailureRecovery());
    assert(confirmedHealthOutageAfterPageFailure());
    assert(successfulNavigationResetsHealth());
    std::cout<<"6 startup reconnect policy tests passed\n";
}
