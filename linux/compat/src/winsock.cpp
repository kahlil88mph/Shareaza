//
// winsock.cpp (Linux compatibility layer): the Winsock event model, accept
// conditions and the asynchronous resolver.
//
// The engine's network threads (network, handshakes, transfers, chat) sleep
// on a wakeup event with a timeout, then poll their sockets. Winsock sets
// the event when a selected socket has news (WSAEventSelect) and keeps a
// record of what happened (FD_CONNECT with its result, FD_CLOSE, ...) for
// WSAEnumNetworkEvents. Here one watcher thread waits on all selected
// sockets with epoll, edge-triggered (an event is recorded when the state
// changes, as Winsock posts one per change), and does the same.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include <winsock2.h>
#include <compat/handles.h>

// The real calls, not the Winsock-shaped wrappers
#undef setsockopt
#undef closesocket

#include <cerrno>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <sys/epoll.h>

namespace {

// What the watcher knows about one socket.
struct SocketRecord
{
	uint32_t	nGeneration = 0;		// tells a reused descriptor from the closed one
	WSAEVENT	hEvent = NULL;
	long		nMask = 0;				// selected FD_* events
	long		nPending = 0;			// happened, not yet enumerated
	int			nError[ FD_MAX_EVENTS ] = {};
	bool		bStream = true;
	bool		bListening = false;
	bool		bConnecting = false;	// a connect is in progress: FD_CONNECT is due
	bool		bConnected = false;
	bool		bWatched = false;		// in the epoll set
};

int SocketError(int fd)
{
	int nError = 0;
	socklen_t n = sizeof( nError );
	if ( ::getsockopt( fd, SOL_SOCKET, SO_ERROR, &nError, &n ) != 0 )
		return errno;
	return nError;
}

bool IsDescriptor(int fd)
{
	return fd >= 0 && fcntl( fd, F_GETFD ) != -1;
}

class CWatcher
{
public:
	static CWatcher& Get()
	{
		// Never destroyed: the thread may still be waiting at exit.
		static CWatcher* p = new CWatcher();
		return *p;
	}

	int Select(int fd, WSAEVENT hEvent, long nMask)
	{
		std::lock_guard< std::mutex > l( m_oLock );
		SocketRecord& r = Record( fd );
		r.hEvent = hEvent;
		r.nMask = nMask;
		// "Issuing a WSAEventSelect clears the internal network event record";
		// re-arming below reports the conditions that hold now.
		r.nPending = 0;
		memset( r.nError, 0, sizeof( r.nError ) );
		if ( nMask == 0 )
		{
			if ( r.bWatched )
				epoll_ctl( m_nEpoll, EPOLL_CTL_DEL, fd, NULL );
			r.bWatched = false;
			return 0;
		}
		return Arm( fd, r );
	}

	int Enumerate(int fd, LPWSANETWORKEVENTS pEvents)
	{
		std::lock_guard< std::mutex > l( m_oLock );
		memset( pEvents, 0, sizeof( *pEvents ) );
		auto i = m_oRecords.find( fd );
		if ( i == m_oRecords.end() )
			return 0;
		pEvents->lNetworkEvents = i->second.nPending;
		memcpy( pEvents->iErrorCode, i->second.nError, sizeof( pEvents->iErrorCode ) );
		i->second.nPending = 0;
		memset( i->second.nError, 0, sizeof( i->second.nError ) );
		return 0;
	}

	void Connecting(int fd)
	{
		std::lock_guard< std::mutex > l( m_oLock );
		SocketRecord& r = Record( fd );
		r.bStream = true;
		r.bListening = false;
		r.bConnecting = true;
		r.bConnected = false;
		// The connect may have finished before this: re-arming reports it.
		if ( r.bWatched )
			Arm( fd, r );
	}

	void Forget(int fd)
	{
		std::lock_guard< std::mutex > l( m_oLock );
		auto i = m_oRecords.find( fd );
		if ( i == m_oRecords.end() )
			return;
		if ( i->second.bWatched )
			epoll_ctl( m_nEpoll, EPOLL_CTL_DEL, fd, NULL );
		m_oRecords.erase( i );
	}

private:
	CWatcher()
		: m_nEpoll( epoll_create1( EPOLL_CLOEXEC ) )
		, m_nNextGeneration( 1 )
	{
		std::thread( [ this ] { Run(); } ).detach();
	}

	SocketRecord& Record(int fd)
	{
		auto i = m_oRecords.find( fd );
		if ( i != m_oRecords.end() )
			return i->second;
		SocketRecord& r = m_oRecords[ fd ];
		r.nGeneration = m_nNextGeneration++;
		int nType = 0, nListening = 0;
		socklen_t n = sizeof( nType );
		if ( ::getsockopt( fd, SOL_SOCKET, SO_TYPE, &nType, &n ) == 0 )
			r.bStream = ( nType == SOCK_STREAM );
		n = sizeof( nListening );
		if ( r.bStream && ::getsockopt( fd, SOL_SOCKET, SO_ACCEPTCONN, &nListening, &n ) == 0 )
			r.bListening = ( nListening != 0 );
		if ( r.bStream && ! r.bListening )
		{
			sockaddr_storage sa;
			socklen_t nLen = sizeof( sa );
			r.bConnected = ( ::getpeername( fd, (sockaddr*)&sa, &nLen ) == 0 );
		}
		return r;
	}

	// (Re)arm an edge-triggered watch: epoll reports the current state once.
	int Arm(int fd, SocketRecord& r)
	{
		epoll_event ev = {};
		ev.events = EPOLLET | EPOLLIN | EPOLLOUT | EPOLLRDHUP;
		ev.data.u64 = ( (uint64_t)r.nGeneration << 32 ) | (uint32_t)fd;
		if ( epoll_ctl( m_nEpoll, r.bWatched ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, fd, &ev ) != 0 )
			return SOCKET_ERROR;
		r.bWatched = true;
		return 0;
	}

	void Run()
	{
		epoll_event ev[ 64 ];
		for ( ;; )
		{
			const int n = epoll_wait( m_nEpoll, ev, 64, -1 );
			if ( n < 0 )
			{
				if ( errno == EINTR )
					continue;
				return;
			}
			std::lock_guard< std::mutex > l( m_oLock );
			for ( int i = 0; i < n; ++i )
			{
				const int fd = (int)(uint32_t)ev[ i ].data.u64;
				auto it = m_oRecords.find( fd );
				if ( it != m_oRecords.end() && it->second.nGeneration == (uint32_t)( ev[ i ].data.u64 >> 32 ) )
					Apply( fd, it->second, ev[ i ].events );
			}
		}
	}

	void Apply(int fd, SocketRecord& r, uint32_t nEvents)
	{
		long nAdd = 0;
		int nError[ FD_MAX_EVENTS ] = {};

		if ( ! r.bStream )
		{
			if ( nEvents & EPOLLERR )
				SocketError( fd );		// an ICMP error: clear it, as Winsock drops it
			if ( nEvents & EPOLLIN )
				nAdd |= FD_READ;
			if ( nEvents & EPOLLOUT )
				nAdd |= FD_WRITE;
		}
		else if ( r.bListening )
		{
			if ( nEvents & EPOLLIN )
				nAdd |= FD_ACCEPT;
		}
		else if ( r.bConnecting )
		{
			if ( nEvents & ( EPOLLERR | EPOLLHUP ) )
			{
				const int nResult = SocketError( fd );
				r.bConnecting = false;
				nAdd |= FD_CONNECT;
				nError[ FD_CONNECT_BIT ] = nResult ? nResult : ECONNREFUSED;
			}
			else if ( nEvents & EPOLLOUT )
			{
				r.bConnecting = false;
				r.bConnected = true;
				nAdd |= FD_CONNECT | FD_WRITE;
				if ( nEvents & EPOLLIN )
					nAdd |= FD_READ;
				if ( nEvents & EPOLLRDHUP )
					nAdd |= FD_CLOSE;
			}
		}
		else if ( r.bConnected )
		{
			if ( nEvents & EPOLLIN )
				nAdd |= FD_READ;
			if ( nEvents & EPOLLOUT )
				nAdd |= FD_WRITE;
			if ( nEvents & EPOLLERR )
			{
				nAdd |= FD_CLOSE;
				const int nResult = SocketError( fd );
				nError[ FD_CLOSE_BIT ] = nResult ? nResult : ECONNRESET;
			}
			else if ( nEvents & ( EPOLLRDHUP | EPOLLHUP ) )
				nAdd |= FD_CLOSE;
		}
		// else: a stream socket that is neither listening nor connecting
		// (epoll calls it hung up); nothing to report until WSAConnect.

		nAdd &= r.nMask;
		if ( ! nAdd )
			return;
		for ( int nBit = 0; nBit < FD_MAX_EVENTS; ++nBit )
			if ( nAdd & ( 1 << nBit ) )
				r.nError[ nBit ] = nError[ nBit ];
		r.nPending |= nAdd;
		if ( r.hEvent )
			SetEvent( r.hEvent );
	}

	std::mutex m_oLock;
	std::unordered_map< int, SocketRecord > m_oRecords;
	const int m_nEpoll;
	uint32_t m_nNextGeneration;
};

} // namespace

int compat_setsockopt(SOCKET s, int nLevel, int nName, const void* pValue, int nLength)
{
	if ( nLevel == SOL_SOCKET && nName == SO_EXCLUSIVEADDRUSE )
		return 0;
	// Winsock takes "\x01", 1 for a BOOL option; Linux wants an int.
	if ( pValue && nLength > 0 && nLength < (int)sizeof( int ) && ( nLevel == SOL_SOCKET || nLevel == IPPROTO_TCP ) )
	{
		const int nValue = *(const unsigned char*)pValue;
		return ::setsockopt( s, nLevel, nName, &nValue, sizeof( nValue ) );
	}
	return ::setsockopt( s, nLevel, nName, pValue, (socklen_t)nLength );
}

int WSAStartup(WORD wVersionRequested, LPWSADATA lpWSAData)
{
	if ( lpWSAData )
	{
		memset( lpWSAData, 0, sizeof( *lpWSAData ) );
		lpWSAData->wVersion = wVersionRequested;
		lpWSAData->wHighVersion = MAKEWORD( 2, 2 );
		strcpy( lpWSAData->szDescription, "Linux sockets" );
		lpWSAData->iMaxSockets = 0xffff;
		lpWSAData->iMaxUdpDg = 0xffff;
	}
	return 0;
}

int WSACleanup()
{
	return 0;
}

int WSAEventSelect(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents)
{
	if ( ! IsDescriptor( s ) )
	{
		WSASetLastError( WSAENOTSOCK );
		return SOCKET_ERROR;
	}
	if ( lNetworkEvents )
		fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK );
	return CWatcher::Get().Select( s, hEventObject, lNetworkEvents );
}

int WSAEnumNetworkEvents(SOCKET s, WSAEVENT hEventObject, LPWSANETWORKEVENTS lpNetworkEvents)
{
	if ( ! lpNetworkEvents )
	{
		WSASetLastError( WSAEFAULT );
		return SOCKET_ERROR;
	}
	if ( ! IsDescriptor( s ) )
	{
		WSASetLastError( WSAENOTSOCK );
		return SOCKET_ERROR;
	}
	const int r = CWatcher::Get().Enumerate( s, lpNetworkEvents );
	if ( hEventObject )
		ResetEvent( hEventObject );
	return r;
}

int WSAConnect(SOCKET s, const SOCKADDR* pName, int nNameLength, LPWSABUF, LPWSABUF, LPQOS, LPQOS)
{
	if ( ::connect( s, pName, (socklen_t)nNameLength ) == 0 )
	{
		CWatcher::Get().Connecting( s );	// FD_CONNECT still follows, as on Windows
		return 0;
	}
	if ( errno == EINPROGRESS )
	{
		CWatcher::Get().Connecting( s );
		WSASetLastError( WSAEWOULDBLOCK );
	}
	return SOCKET_ERROR;
}

SOCKET WSAAccept(SOCKET s, SOCKADDR* pAddress, int* pnLength, LPCONDITIONPROC lpfnCondition, DWORD_PTR dwCallbackData)
{
	sockaddr_storage sa = {};
	socklen_t nLength = sizeof( sa );
	const int fd = ::accept4( s, (sockaddr*)&sa, &nLength, SOCK_NONBLOCK | SOCK_CLOEXEC );
	if ( fd < 0 )
		return INVALID_SOCKET;

	if ( lpfnCondition )
	{
		WSABUF oCaller = { (u_long_win)nLength, (char*)&sa };
		sockaddr_storage saLocal = {};
		socklen_t nLocal = sizeof( saLocal );
		::getsockname( fd, (sockaddr*)&saLocal, &nLocal );
		WSABUF oCallee = { (u_long_win)nLocal, (char*)&saLocal };
		GROUP g = 0;
		if ( lpfnCondition( &oCaller, NULL, NULL, NULL, &oCallee, NULL, &g, dwCallbackData ) != CF_ACCEPT )
		{
			const LINGER ls = { 1, 0 };		// reset, as a refused connection is
			::setsockopt( fd, SOL_SOCKET, SO_LINGER, &ls, sizeof( ls ) );
			::close( fd );
			WSASetLastError( WSAECONNREFUSED );
			return INVALID_SOCKET;
		}
	}

	if ( pAddress && pnLength )
	{
		const int nCopy = (int)nLength < *pnLength ? (int)nLength : *pnLength;
		memcpy( pAddress, &sa, nCopy > 0 ? nCopy : 0 );
		*pnLength = (int)nLength;
	}
	return fd;
}

int compat_closesocket(SOCKET s)
{
	CWatcher::Get().Forget( s );
	return ::close( s );
}

// ---------------------------------------------------------------------------
// Asynchronous resolver

namespace {

struct ResolveRequest
{
	HWND		hWnd;
	UINT		nMsg;
	std::string	sName;
	char*		pBuffer;
	int			nBufferLength;
};

std::mutex& ResolveLock() { static std::mutex m; return m; }
std::map< UINT_PTR, ResolveRequest >& Requests() { static std::map< UINT_PTR, ResolveRequest > m; return m; }
UINT_PTR g_nNextRequest = 1;

// The sink stands in for the main window's message queue: one message at a time.
std::mutex& SinkLock() { static std::mutex m; return m; }
std::function< void(HWND, UINT, WPARAM, LPARAM) >& Sink() { static std::function< void(HWND, UINT, WPARAM, LPARAM) > f; return f; }

void Resolve(UINT_PTR nHandle, std::string sName)
{
	std::vector< uint32_t > oAddresses;
	int nError = 0;

	addrinfo oHints = {};
	oHints.ai_family = AF_INET;
	oHints.ai_socktype = SOCK_STREAM;
	addrinfo* pResult = NULL;
	const int r = getaddrinfo( sName.c_str(), NULL, &oHints, &pResult );
	if ( r == 0 )
	{
		for ( addrinfo* p = pResult; p; p = p->ai_next )
		{
			if ( p->ai_family != AF_INET )
				continue;
			uint32_t nAddress;
			memcpy( &nAddress, &( (const struct ::sockaddr_in*)p->ai_addr )->sin_addr, 4 );
			bool bSeen = false;
			for ( uint32_t n : oAddresses )
				bSeen |= ( n == nAddress );
			if ( ! bSeen )
				oAddresses.push_back( nAddress );
		}
		freeaddrinfo( pResult );
		if ( oAddresses.empty() )
			nError = WSANO_DATA;
	}
	else if ( r == EAI_NONAME )
		nError = WSAHOST_NOT_FOUND;
#ifdef EAI_NODATA
	else if ( r == EAI_NODATA )
		nError = WSANO_DATA;
#endif
	else if ( r == EAI_AGAIN )
		nError = WSATRY_AGAIN;
	else
		nError = WSANO_RECOVERY;

	HWND hWnd;
	UINT nMsg;
	WORD nSize = 0;
	{
		std::lock_guard< std::mutex > l( ResolveLock() );
		auto i = Requests().find( nHandle );
		if ( i == Requests().end() )
			return;		// cancelled: the buffer may be gone
		ResolveRequest& oRequest = i->second;
		if ( ! nError )
		{
			if ( compat::BuildHostEnt( oRequest.sName.c_str(), oAddresses.data(), oAddresses.size(),
				oRequest.pBuffer, (size_t)oRequest.nBufferLength ) )
				nSize = (WORD)oRequest.nBufferLength;
			else
				nError = WSAENOBUFS;
		}
		hWnd = oRequest.hWnd;
		nMsg = oRequest.nMsg;
		Requests().erase( i );
	}

	std::lock_guard< std::mutex > l( SinkLock() );
	if ( Sink() )
		Sink()( hWnd, nMsg, (WPARAM)nHandle, WSAMAKEASYNCREPLY( nSize, nError ) );
}

} // namespace

namespace compat {

void SetAsyncMessageSink(std::function< void(HWND, UINT, WPARAM, LPARAM) > fnSink)
{
	std::lock_guard< std::mutex > l( SinkLock() );
	Sink() = std::move( fnSink );
}

bool BuildHostEnt(const char* pszName, const uint32_t* pAddresses, size_t nAddresses, char* pBuffer, size_t nBufferLength)
{
	// [hostent][aliases: NULL][address list ... NULL][addresses][name]
	const size_t nName = strlen( pszName ) + 1;
	const size_t nHeader = ( sizeof( hostent ) + sizeof( char* ) - 1 ) / sizeof( char* ) * sizeof( char* );
	const size_t nLists = sizeof( char* ) * ( 1 + nAddresses + 1 );
	const size_t nTotal = nHeader + nLists + 4 * nAddresses + nName;
	if ( ! pBuffer || nTotal > nBufferLength || ( (uintptr_t)pBuffer % alignof( hostent ) ) )
		return false;

	hostent* pHost = (hostent*)pBuffer;
	char** pAliases = (char**)( pBuffer + nHeader );
	char** pList = pAliases + 1;
	char* pData = (char*)( pList + nAddresses + 1 );
	char* pNameCopy = pData + 4 * nAddresses;

	memcpy( pNameCopy, pszName, nName );
	pAliases[ 0 ] = NULL;
	for ( size_t i = 0; i < nAddresses; ++i )
	{
		memcpy( pData + 4 * i, &pAddresses[ i ], 4 );
		pList[ i ] = pData + 4 * i;
	}
	pList[ nAddresses ] = NULL;

	pHost->h_name = pNameCopy;
	pHost->h_aliases = pAliases;
	pHost->h_addrtype = AF_INET;
	pHost->h_length = 4;
	pHost->h_addr_list = pList;
	return true;
}

} // namespace compat

HANDLE WSAAsyncGetHostByName(HWND hWnd, u_int wMsg, const char* pszName, char* pBuffer, int nBufferLength)
{
	if ( ! pszName || ! pBuffer || nBufferLength <= 0 )
	{
		WSASetLastError( WSAEINVAL );
		return NULL;
	}
	UINT_PTR nHandle;
	{
		std::lock_guard< std::mutex > l( ResolveLock() );
		nHandle = g_nNextRequest++;
		Requests()[ nHandle ] = ResolveRequest{ hWnd, wMsg, pszName, pBuffer, nBufferLength };
	}
	try
	{
		std::thread( Resolve, nHandle, std::string( pszName ) ).detach();
	}
	catch ( ... )
	{
		std::lock_guard< std::mutex > l( ResolveLock() );
		Requests().erase( nHandle );
		WSASetLastError( WSAENOBUFS );
		return NULL;
	}
	return (HANDLE)nHandle;
}

int WSACancelAsyncRequest(HANDLE hAsyncTaskHandle)
{
	std::lock_guard< std::mutex > l( ResolveLock() );
	if ( Requests().erase( (UINT_PTR)hAsyncTaskHandle ) == 0 )
	{
		WSASetLastError( WSAEINVAL );	// finished, or never started
		return SOCKET_ERROR;
	}
	return 0;
}
