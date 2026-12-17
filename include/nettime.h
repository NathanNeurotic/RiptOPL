#ifndef __NETTIME_H
#define __NETTIME_H

// Main menu -> Date and Time -> Set from Internet (Launchstation issue 346 request).
enum {
    NETTIME_OK = 0,
    NETTIME_ERR_NETBUSY, // UDPBD or UDPFS owns the network adapter
    NETTIME_ERR_NETWORK, // no link or no address
    NETTIME_ERR_SERVER,  // no server answered with a usable Date header
    NETTIME_ERR_DNS,     // the network is up, but no server name could be looked up
};

// Parses an HTTP "Date: Fri, 13 Nov 2026 03:37:42 GMT" header out of a response header block.
// t receives year, month, day, hour, minute, second in UTC. Returns 1 when a date in 2000-2099
// was found.
int netTimeParseDate(const char *headers, int t[6]);

// 1 when UDPBD or UDPFS owns the network adapter or is the chosen protocol: netTimeFetch then
// refuses. Date and Time takes the adapter for the request (selfUpdateTakeNic) where it can.
int netTimeNicBusy(void);

// Brings the network up if needed and reads the current UTC time from a web server's Date header
// over plain HTTP (the console clock may be too wrong for HTTPS). Every wait is bounded.
// With a fixed address that cannot look a server name up and no share connected through it, it asks
// the router for an address (DHCP) and tries once more. The saved settings are not changed.
int netTimeFetch(int t[6]);

// The question alone, on a network that is already up (clocksync.cpp): 1 with the UTC time, 0 when no server gave
// one, -1 when the first server's name could not be looked up. A failed lookup takes seconds, so it is the last.
// Once *stop is set, no further server is asked.
int netTimeAskServers(int t[6], const volatile int *stop);

// The DHCP step above, shared with Check for Updates. netTimeUseDhcp returns 0 once the router gave
// an address; netTimeDhcpInUse is 1 from then on, until the Network page changes the settings and
// calls netTimeForgetDhcp: the new settings are tried as saved first.
int netTimeUseDhcp(void);
int netTimeDhcpInUse(void);
void netTimeForgetDhcp(void);

#endif
