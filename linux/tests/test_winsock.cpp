// Tests for the Winsock event model, accept conditions and the resolver
// (compat/src/winsock.cpp), over real loopback sockets.

#include <windows.h>
#include <winsock2.h>
#include <compat/handles.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

// Wait for the event, then collect what the socket recorded; repeat until
// all of nWant arrived or two seconds passed.
static long WaitFor(SOCKET s, HANDLE hEvent, long nWant, WSANETWORKEVENTS* pAll = NULL)
{
	long nGot = 0;
	WSANETWORKEVENTS oAll = {};
	const DWORD tEnd = GetTickCount() + 2000;
	while ( ( nGot & nWant ) != nWant && GetTickCount() < tEnd )
	{
		WaitForSingleObject( hEvent, 100 );
		WSANETWORKEVENTS e = {};
		if ( WSAEnumNetworkEvents( s, hEvent, &e ) != 0 )
			break;
		for ( int i = 0; i < FD_MAX_EVENTS; ++i )
			if ( e.lNetworkEvents & ( 1 << i ) )
				oAll.iErrorCode[ i ] = e.iErrorCode[ i ];
		nGot |= e.lNetworkEvents;
	}
	oAll.lNetworkEvents = nGot;
	if ( pAll )
		*pAll = oAll;
	return nGot;
}

static SOCKET Listener(SOCKADDR_IN& sa)
{
	SOCKET s = socket( PF_INET, SOCK_STREAM, IPPROTO_TCP );
	sa = {};
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	bind( s, (SOCKADDR*)&sa, sizeof( sa ) );
	int n = sizeof( sa );
	getsockname( s, (SOCKADDR*)&sa, &n );
	listen( s, 8 );
	return s;
}

static SOCKADDR_IN g_saCaller;
static int g_nConditionCalls = 0;
static bool g_bReject = false;

static int CALLBACK Condition(LPWSABUF lpCallerId, LPWSABUF, LPQOS, LPQOS, LPWSABUF lpCalleeId, LPWSABUF, GROUP*, DWORD_PTR nData)
{
	++g_nConditionCalls;
	if ( ! lpCallerId || lpCallerId->len < sizeof( SOCKADDR_IN ) || ! lpCalleeId || nData != 42 )
		return CF_REJECT;
	memcpy( &g_saCaller, lpCallerId->buf, sizeof( g_saCaller ) );
	return g_bReject ? CF_REJECT : CF_ACCEPT;
}

static void TestConnectAcceptReadClose()
{
	HANDLE hListen = CreateEvent( NULL, FALSE, FALSE, NULL );
	HANDLE hClient = CreateEvent( NULL, FALSE, FALSE, NULL );
	HANDLE hServer = CreateEvent( NULL, FALSE, FALSE, NULL );

	SOCKADDR_IN sa;
	SOCKET l = Listener( sa );
	CHECK( WSAEventSelect( l, hListen, FD_ACCEPT ) == 0 );

	SOCKET c = socket( PF_INET, SOCK_STREAM, IPPROTO_TCP );
	CHECK( setsockopt( c, IPPROTO_TCP, TCP_NODELAY, "\x01", 1 ) == 0 );		// Winsock's one-byte BOOL
	int nDelay = 0;
	socklen_t nLen = sizeof( nDelay );
	CHECK( ::getsockopt( c, IPPROTO_TCP, TCP_NODELAY, &nDelay, &nLen ) == 0 && nDelay == 1 );
	CHECK( setsockopt( c, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, "\x01", 1 ) == 0 );

	CHECK( WSAEventSelect( c, hClient, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE ) == 0 );
	CHECK( fcntl( c, F_GETFL ) & O_NONBLOCK );		// selecting events makes it non-blocking

	const int r = WSAConnect( c, (SOCKADDR*)&sa, sizeof( sa ), NULL, NULL, NULL, NULL );
	CHECK( r == 0 || WSAGetLastError() == WSAEWOULDBLOCK );

	// The listener reports FD_ACCEPT; the condition sees the caller's address
	CHECK( WaitFor( l, hListen, FD_ACCEPT ) & FD_ACCEPT );
	SOCKADDR_IN saPeer = {};
	int nPeer = sizeof( saPeer );
	g_nConditionCalls = 0;
	SOCKET a = WSAAccept( l, (SOCKADDR*)&saPeer, &nPeer, Condition, 42 );
	CHECK( a != INVALID_SOCKET );
	CHECK( g_nConditionCalls == 1 );
	CHECK( nPeer == sizeof( SOCKADDR_IN ) && saPeer.sin_family == AF_INET );
	CHECK( saPeer.sin_addr.s_addr == htonl( INADDR_LOOPBACK ) && saPeer.sin_port == g_saCaller.sin_port );
	CHECK( fcntl( a, F_GETFL ) & O_NONBLOCK );
	// Nothing else is waiting
	CHECK( WSAAccept( l, NULL, NULL, NULL, 0 ) == INVALID_SOCKET && WSAGetLastError() == WSAEWOULDBLOCK );

	// The client gets FD_CONNECT without an error, and may write
	WSANETWORKEVENTS e;
	CHECK( ( WaitFor( c, hClient, FD_CONNECT | FD_WRITE, &e ) & ( FD_CONNECT | FD_WRITE ) ) == ( FD_CONNECT | FD_WRITE ) );
	CHECK( e.iErrorCode[ FD_CONNECT_BIT ] == 0 );
	// ... once: the record was handed over
	WSANETWORKEVENTS e2 = {};
	CHECK( WSAEnumNetworkEvents( c, NULL, &e2 ) == 0 && e2.lNetworkEvents == 0 );

	// int* lengths, as Winsock takes them
	SOCKADDR_IN saLocal = {};
	int nLocal = sizeof( saLocal );
	CHECK( getsockname( c, (SOCKADDR*)&saLocal, &nLocal ) == 0 && saLocal.sin_port == saPeer.sin_port );
	SOCKADDR_IN saRemote = {};
	int nRemote = sizeof( saRemote );
	CHECK( getpeername( c, (SOCKADDR*)&saRemote, &nRemote ) == 0 && saRemote.sin_port == sa.sin_port );

	// Data from the server: FD_READ
	CHECK( WSAEventSelect( a, hServer, FD_READ | FD_WRITE | FD_CLOSE ) == 0 );
	CHECK( send( a, "hello", 5, 0 ) == 5 );
	CHECK( WaitFor( c, hClient, FD_READ ) & FD_READ );
	char b[ 16 ] = {};
	CHECK( recv( c, b, sizeof( b ), 0 ) == 5 && memcmp( b, "hello", 5 ) == 0 );
	CHECK( recv( c, b, sizeof( b ), 0 ) == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK );

	// A new arrival is a new FD_READ
	CHECK( send( a, "again", 5, 0 ) == 5 );
	CHECK( WaitFor( c, hClient, FD_READ ) & FD_READ );
	CHECK( recv( c, b, sizeof( b ), 0 ) == 5 );

	// Data the other way
	CHECK( send( c, "ping", 4, 0 ) == 4 );
	CHECK( WaitFor( a, hServer, FD_READ ) & FD_READ );
	CHECK( recv( a, b, sizeof( b ), 0 ) == 4 );

	// The server hangs up: FD_CLOSE, graceful
	shutdown( a, SD_BOTH );
	closesocket( a );
	CHECK( WaitFor( c, hClient, FD_CLOSE, &e ) & FD_CLOSE );
	CHECK( e.iErrorCode[ FD_CLOSE_BIT ] == 0 );
	CHECK( recv( c, b, sizeof( b ), 0 ) == 0 );

	// Writing to the closed connection fails without SIGPIPE
	send( c, "x", 1, 0 );
	std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
	CHECK( send( c, "x", 1, 0 ) == SOCKET_ERROR );

	// Unselecting stops the events
	CHECK( WSAEventSelect( c, NULL, 0 ) == 0 );
	CHECK( closesocket( c ) == 0 );
	CHECK( WSAEnumNetworkEvents( c, NULL, &e2 ) == SOCKET_ERROR && WSAGetLastError() == WSAENOTSOCK );
	closesocket( l );
	CloseHandle( hListen );
	CloseHandle( hClient );
	CloseHandle( hServer );
}

static void TestRefused()
{
	// A port nobody listens on: bind one, then close it
	SOCKADDR_IN sa;
	SOCKET l = Listener( sa );
	closesocket( l );

	HANDLE h = CreateEvent( NULL, FALSE, FALSE, NULL );
	SOCKET c = socket( PF_INET, SOCK_STREAM, IPPROTO_TCP );
	CHECK( WSAEventSelect( c, h, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE ) == 0 );
	const int r = WSAConnect( c, (SOCKADDR*)&sa, sizeof( sa ), NULL, NULL, NULL, NULL );
	CHECK( r == SOCKET_ERROR );
	if ( WSAGetLastError() == WSAEWOULDBLOCK )
	{
		WSANETWORKEVENTS e;
		CHECK( WaitFor( c, h, FD_CONNECT, &e ) & FD_CONNECT );
		CHECK( e.iErrorCode[ FD_CONNECT_BIT ] == WSAECONNREFUSED );
		CHECK( ! ( e.lNetworkEvents & FD_WRITE ) );
	}
	else
		CHECK( WSAGetLastError() == WSAECONNREFUSED );
	closesocket( c );
	CloseHandle( h );
}

static void TestConnectBeforeSelect()
{
	// The engine connects first and selects events afterwards (CConnection::
	// ConnectTo, then the owner's WSAEventSelect): FD_CONNECT still arrives.
	SOCKADDR_IN sa;
	SOCKET l = Listener( sa );
	SOCKET c = socket( PF_INET, SOCK_STREAM, IPPROTO_TCP );
	u_long_win nOn = 1;
	ioctlsocket( c, FIONBIO, &nOn );
	const int r = WSAConnect( c, (SOCKADDR*)&sa, sizeof( sa ), NULL, NULL, NULL, NULL );
	CHECK( r == 0 || WSAGetLastError() == WSAEWOULDBLOCK );
	std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );		// connected by now

	HANDLE h = CreateEvent( NULL, FALSE, FALSE, NULL );
	CHECK( WSAEventSelect( c, h, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE ) == 0 );
	WSANETWORKEVENTS e;
	CHECK( WaitFor( c, h, FD_CONNECT, &e ) & FD_CONNECT );
	CHECK( e.iErrorCode[ FD_CONNECT_BIT ] == 0 );
	closesocket( c );
	closesocket( l );
	CloseHandle( h );
}

static void TestRejected()
{
	HANDLE hListen = CreateEvent( NULL, FALSE, FALSE, NULL );
	HANDLE hClient = CreateEvent( NULL, FALSE, FALSE, NULL );
	SOCKADDR_IN sa;
	SOCKET l = Listener( sa );
	WSAEventSelect( l, hListen, FD_ACCEPT );
	SOCKET c = socket( PF_INET, SOCK_STREAM, IPPROTO_TCP );
	WSAEventSelect( c, hClient, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE );
	WSAConnect( c, (SOCKADDR*)&sa, sizeof( sa ), NULL, NULL, NULL, NULL );
	CHECK( WaitFor( l, hListen, FD_ACCEPT ) & FD_ACCEPT );

	g_bReject = true;
	SOCKADDR_IN saPeer = {};
	int nPeer = sizeof( saPeer );
	CHECK( WSAAccept( l, (SOCKADDR*)&saPeer, &nPeer, Condition, 42 ) == INVALID_SOCKET );
	CHECK( WSAGetLastError() == WSAECONNREFUSED );
	g_bReject = false;

	// The caller sees its connection reset
	WSANETWORKEVENTS e;
	CHECK( WaitFor( c, hClient, FD_CLOSE, &e ) & FD_CLOSE );
	CHECK( e.iErrorCode[ FD_CLOSE_BIT ] == WSAECONNRESET );
	closesocket( c );
	closesocket( l );
	CloseHandle( hListen );
	CloseHandle( hClient );
}

static void TestDatagram()
{
	HANDLE h = CreateEvent( NULL, FALSE, FALSE, NULL );
	SOCKET u = socket( PF_INET, SOCK_DGRAM, IPPROTO_UDP );
	SOCKADDR_IN sa = {};
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	CHECK( bind( u, (SOCKADDR*)&sa, sizeof( sa ) ) == 0 );
	int n = sizeof( sa );
	getsockname( u, (SOCKADDR*)&sa, &n );
	CHECK( WSAEventSelect( u, h, FD_READ ) == 0 );

	SOCKET v = socket( PF_INET, SOCK_DGRAM, IPPROTO_UDP );
	CHECK( sendto( v, "udp", 3, 0, (SOCKADDR*)&sa, sizeof( sa ) ) == 3 );
	CHECK( WaitFor( u, h, FD_READ ) & FD_READ );
	char b[ 8 ];
	SOCKADDR_IN saFrom = {};
	int nFrom = sizeof( saFrom );
	CHECK( recvfrom( u, b, sizeof( b ), 0, (SOCKADDR*)&saFrom, &nFrom ) == 3 );
	CHECK( nFrom == sizeof( SOCKADDR_IN ) && saFrom.sin_addr.s_addr == htonl( INADDR_LOOPBACK ) );
	closesocket( u );
	closesocket( v );
	CloseHandle( h );
}

static void TestReusedDescriptor()
{
	// A closed socket's descriptor comes back for the next socket; nothing
	// recorded for the old one may show up on the new one.
	HANDLE h = CreateEvent( NULL, FALSE, FALSE, NULL );
	SOCKET u = socket( PF_INET, SOCK_DGRAM, IPPROTO_UDP );
	SOCKADDR_IN sa = {};
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	bind( u, (SOCKADDR*)&sa, sizeof( sa ) );
	int n = sizeof( sa );
	getsockname( u, (SOCKADDR*)&sa, &n );
	WSAEventSelect( u, h, FD_READ );
	SOCKET v = socket( PF_INET, SOCK_DGRAM, IPPROTO_UDP );
	sendto( v, "x", 1, 0, (SOCKADDR*)&sa, sizeof( sa ) );
	WaitForSingleObject( h, 1000 );
	closesocket( u );

	SOCKET w = socket( PF_INET, SOCK_DGRAM, IPPROTO_UDP );
	CHECK( w == u );
	WSANETWORKEVENTS e = {};
	CHECK( WSAEnumNetworkEvents( w, NULL, &e ) == 0 && e.lNetworkEvents == 0 );
	closesocket( w );
	closesocket( v );
	CloseHandle( h );
}

static void TestHostEnt()
{
	alignas( hostent ) char b[ MAXGETHOSTSTRUCT ];
	const uint32_t a[ 2 ] = { htonl( 0x0a000001 ), htonl( 0xc0a80102 ) };
	CHECK( compat::BuildHostEnt( "example.org", a, 2, b, sizeof( b ) ) );
	const hostent* p = (const hostent*)b;
	CHECK( strcmp( p->h_name, "example.org" ) == 0 );
	CHECK( p->h_aliases && p->h_aliases[ 0 ] == NULL );
	CHECK( p->h_addrtype == AF_INET && p->h_length == 4 );
	CHECK( p->h_addr_list[ 2 ] == NULL );
	CHECK( memcmp( p->h_addr_list[ 1 ], &a[ 1 ], 4 ) == 0 );
	const IN_ADDR* pAddress = (const IN_ADDR*)p->h_addr;		// as CNetwork::OnWinsock reads it
	CHECK( pAddress->s_addr == a[ 0 ] );
	// Every pointer stays inside the buffer
	CHECK( (const char*)p->h_name > b && (const char*)p->h_name < b + sizeof( b ) );
	// Too small
	CHECK( ! compat::BuildHostEnt( "example.org", a, 2, b, sizeof( hostent ) + 8 ) );
}

static std::mutex g_oMessagesLock;
static std::vector< std::pair< WPARAM, LPARAM > > g_oMessages;

static void TestResolver()
{
	compat::SetAsyncMessageSink( [] (HWND, UINT nMsg, WPARAM wParam, LPARAM lParam)
	{
		if ( nMsg != WM_APP + 101 )
			return;
		std::lock_guard< std::mutex > l( g_oMessagesLock );
		g_oMessages.push_back( { wParam, lParam } );
	} );

	struct { union { char b[ MAXGETHOSTSTRUCT ]; hostent h; }; } oResult;
	HANDLE hAsync = WSAAsyncGetHostByName( NULL, WM_APP + 101, "localhost", oResult.b, sizeof( oResult.b ) );
	CHECK( hAsync != NULL );

	struct { union { char b[ MAXGETHOSTSTRUCT ]; hostent h; }; } oBad;
	HANDLE hBad = WSAAsyncGetHostByName( NULL, WM_APP + 101, "no-such-host.invalid", oBad.b, sizeof( oBad.b ) );
	CHECK( hBad != NULL && hBad != hAsync );

	const DWORD tEnd = GetTickCount() + 5000;
	for ( ;; )
	{
		{
			std::lock_guard< std::mutex > l( g_oMessagesLock );
			if ( g_oMessages.size() >= 2 || GetTickCount() > tEnd )
				break;
		}
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	}

	std::lock_guard< std::mutex > l( g_oMessagesLock );
	CHECK( g_oMessages.size() == 2 );
	for ( const auto& m : g_oMessages )
	{
		if ( (HANDLE)m.first == hAsync )
		{
			CHECK( WSAGETASYNCERROR( m.second ) == 0 );
			const IN_ADDR* pAddress = (const IN_ADDR*)oResult.h.h_addr;
			CHECK( pAddress->s_addr == htonl( INADDR_LOOPBACK ) );
		}
		else
		{
			CHECK( (HANDLE)m.first == hBad );
			CHECK( WSAGETASYNCERROR( m.second ) == WSAHOST_NOT_FOUND || WSAGETASYNCERROR( m.second ) == WSATRY_AGAIN );
		}
	}
	// Finished requests cannot be cancelled
	CHECK( WSACancelAsyncRequest( hAsync ) == SOCKET_ERROR );
	g_oMessages.clear();
}

static void TestCancel()
{
	// A cancelled request posts nothing and leaves the buffer alone
	std::atomic< int > nCalls( 0 );
	compat::SetAsyncMessageSink( [ &nCalls ] (HWND, UINT, WPARAM, LPARAM) { ++nCalls; } );
	char* pBuffer = new char[ MAXGETHOSTSTRUCT ];
	memset( pBuffer, 0x5a, MAXGETHOSTSTRUCT );
	HANDLE h = WSAAsyncGetHostByName( NULL, 1, "localhost", pBuffer, MAXGETHOSTSTRUCT );
	const bool bCancelled = ( WSACancelAsyncRequest( h ) == 0 );
	if ( bCancelled )
	{
		bool bUntouched = true;
		for ( int i = 0; i < MAXGETHOSTSTRUCT; ++i )
			bUntouched &= ( (unsigned char)pBuffer[ i ] == 0x5a );
		delete [] pBuffer;		// as CNetwork::ClearResolve deletes the request
		std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
		CHECK( bUntouched );
		CHECK( nCalls == 0 );
	}
	else
	{
		// It finished first: the message came (or is coming)
		std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
		CHECK( nCalls == 1 );
		delete [] pBuffer;
	}
	compat::SetAsyncMessageSink( nullptr );
}

int main()
{
	WSADATA wsa = {};
	CHECK( WSAStartup( MAKEWORD( 1, 1 ), &wsa ) == 0 && wsa.wVersion == MAKEWORD( 1, 1 ) );

	TestConnectAcceptReadClose();
	TestRefused();
	TestConnectBeforeSelect();
	TestRejected();
	TestDatagram();
	TestReusedDescriptor();
	TestHostEnt();
	TestResolver();
	TestCancel();

	CHECK( WSACleanup() == 0 );
	printf( "winsock: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
