//
// shareaza-daemon: the Shareaza engine as a Linux program without windows.
//
// It starts the engine, runs it until SIGINT, SIGTERM or SIGHUP, then saves
// and stops it. Settings are in $XDG_CONFIG_HOME/shareaza/Shareaza.ini (or
// $SHAREAZA_CONFIG); the read-only data (Schemas, Data, Remote) is found in
// $SHAREAZA_DATA_DIR, else next to the program. An interface can drive it
// through the web remote (Settings: Remote.Enable).
//
//     shareaza-daemon [--connect] [--help]
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Network.h"

#include <csignal>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include <thread>

int main(int argc, char** argv)
{
	bool bConnect = false;
	for ( int i = 1; i < argc; ++i )
	{
		if ( strcmp( argv[ i ], "--connect" ) == 0 )
			bConnect = true;
		else
		{
			printf( "Usage: %s [--connect]\n"
				"  Runs the Shareaza engine until interrupted (Ctrl+C, SIGTERM or SIGHUP).\n"
				"  --connect  connect to the networks now, as well as when\n"
				"             Connection.AutoConnect says so\n", argv[ 0 ] );
			return strcmp( argv[ i ], "--help" ) == 0 ? 0 : 2;
		}
	}

	// Every thread the engine starts inherits this mask, so the signals
	// reach only the waiting thread below; it asks the engine to stop.
	sigset_t oSignals;
	sigemptyset( &oSignals );
	sigaddset( &oSignals, SIGINT );
	sigaddset( &oSignals, SIGTERM );
	sigaddset( &oSignals, SIGHUP );
	pthread_sigmask( SIG_BLOCK, &oSignals, NULL );
	signal( SIGPIPE, SIG_IGN );		// a peer closing a socket is not fatal (send uses MSG_NOSIGNAL too)

	std::thread( [ oSignals ] {
		int nSignal = 0;
		sigwait( &oSignals, &nSignal );
		theApp.Message( MSG_NOTICE, _T("Signal %d: stopping."), nSignal );
		theApp.RequestStop();
	} ).detach();

	if ( ! theApp.Start() )
	{
		theApp.Stop();
		return 1;
	}
	if ( bConnect && ! Network.IsConnected() )
		Network.Connect( TRUE );

	theApp.Run();
	theApp.Stop();
	return 0;
}
