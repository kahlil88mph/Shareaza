// Searches, host browses and private chats without windows
// (linux/engine/SearchSessions, BrowseSessions, PrivateChats), linked into
// the whole engine. Nothing here goes on the network: theApp.m_bClosing makes
// CNetwork::Connect return at once, as it does while Shareaza shuts down.

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "ChatCore.h"
#include "MatchObjects.h"
#include "QueryHit.h"
#include "QuerySearch.h"
#include "SchemaCache.h"
#include "BrowseSessions.h"
#include "PrivateChats.h"
#include "SearchSessions.h"
#include "EDPacket.h"
#include "VendorCache.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

// A hit for a search, as a G2 hub would deliver it
static CQueryHit* MakeHit(const Hashes::Guid& oSearchID, LPCTSTR pszName, QWORD nSize, BYTE nAddress)
{
	CQueryHit* pHit = new CQueryHit( PROTOCOL_G2, oSearchID );
	pHit->m_sName = pszName;
	pHit->m_nSize = nSize;
	pHit->m_bSize = TRUE;
	pHit->m_oSHA1.fromString( CString( _T("sha1:") ) + ( nAddress & 1 ? _T("QLFYWY2RI5WZCTEP6MJKR5CAFGP7FQ5X") : _T("ZNWDKBZDGDIUZ2JAOVXH6M3PJLGSMHUL") ) );
	pHit->m_oClientID = Hashes::Guid();
	pHit->m_oClientID[ 0 ] = nAddress;
	pHit->m_oClientID.validate();
	pHit->m_pAddress.s_addr = htonl( 0x5D000000 | nAddress );		// 93.0.0.x: a public address
	pHit->m_nPort = 6346;
	pHit->m_sNick = _T("peer");
	return pHit;
}

static void TestSearch()
{
	CQuerySearch* pQuery = new CQuerySearch();
	pQuery->m_sSearch = _T("ubuntu iso");
	CQuerySearchPtr pKeep( pQuery );
	CSearchSession* pSession = CQuerySearch::OpenWindow( pQuery );
	CHECK( pSession != NULL );
	if ( ! pSession )
		return;
	CHECK( SearchSessions.Find( pSession->GetID() ) == pSession );
	CHECK( pSession->GetCaption() == _T("ubuntu iso") );
	CHECK( pSession->IsSearching() );
	CHECK( pSession->GetLastSearch() == pQuery );

	// Hits for this search land in it; hits for another do not
	CQueryHit* pHits = MakeHit( pQuery->m_oGUID, _T("ubuntu 24.04 desktop amd64.iso"), 6114656256ull, 1 );
	pHits->m_pVendor = VendorCache.Lookup( _T("GTKG") );
	pHits->m_sCountry = _T("FR");
	pHits->m_pNext = MakeHit( pQuery->m_oGUID, _T("ubuntu iso mirror.iso"), 4700000000ull, 2 );
	CHECK( SearchSessions.OnQueryHits( pHits ) );
	Hashes::Guid oOther;
	oOther[ 0 ] = 0x42;
	oOther.validate();
	CQueryHit* pStray = MakeHit( oOther, _T("unrelated.txt"), 10, 3 );
	CHECK( ! SearchSessions.OnQueryHits( pStray ) );
	pStray->Delete();
	{
		CLockedMatchList pMatches( pSession->GetMatches() );
		CHECK( pMatches->m_nFiles == 2 );
		// The web remote's client and country columns: pointers into the hit,
		// never into a temporary (ASan reports a use after free)
		bool bFound = false;
		for ( DWORD i = 0; i < pMatches->m_nFiles; ++i )
			if ( CMatchFile* pFile = pMatches->m_pFiles[ i ] )
				if ( pFile->m_sName.Find( _T("24.04") ) >= 0 )
				{
					bFound = true;
					CHECK( CString( pFile->GetBestVendorName() ) == _T("Gtk-Gnutella") );
					CHECK( CString( pFile->GetBestCountry() ) == _T("FR") );
				}
		CHECK( bFound );
	}
	CHECK( pSession->GetModified() != 0 );
	pHits->Delete();

	// Stop keeps the results; "search more" resumes
	pSession->Stop();
	CHECK( pSession->IsPaused() );
	CHECK( ! pSession->IsSearching() );
	CQueryHit* pLate = MakeHit( pQuery->m_oGUID, _T("ubuntu late.iso"), 1, 4 );
	CHECK( ! SearchSessions.OnQueryHits( pLate ) );		// a stopped search takes no more hits
	pLate->Delete();

	// The web remote's stop command
	CHECK( pSession->PostMessage( WM_COMMAND, ID_SEARCH_STOP ) );

	// Saved as Data/Searches.dat and loaded back
	const DWORD nID = pSession->GetID();
	CHECK( SearchSessions.Save() );
	SearchSessions.CloseAll();
	CHECK( SearchSessions.GetCount() == 0 );
	CHECK( SearchSessions.Find( nID ) == NULL );
	CHECK( SearchSessions.Load() );
	CHECK( SearchSessions.GetCount() == 1 );
	DWORD nLoadedID = 0;
	{
		CQuickLock oLock( SearchSessions.m_pSection );
		POSITION pos = SearchSessions.GetIterator();
		CSearchSession* pLoaded = pos ? SearchSessions.GetNext( pos ) : NULL;
		CHECK( pLoaded != NULL );
		nLoadedID = pLoaded ? pLoaded->GetID() : 0;
		if ( pLoaded )
		{
			CHECK( pLoaded->GetCaption() == _T("ubuntu iso") );
			CHECK( pLoaded->IsPaused() );		// a loaded search is not running
			CLockedMatchList pMatches( pLoaded->GetMatches() );
			CHECK( pMatches->m_nFiles == 2 );
		}
	}
	CHECK( SearchSessions.Close( nLoadedID ) );
	CHECK( SearchSessions.GetCount() == 0 );

	// The remote's searches have no schema and no metadata: an eDonkey
	// packet is still made (ToEDPacket calls through the NULL m_pXML, whose
	// this == NULL check must survive optimisation)
	{
		CQuerySearchPtr pPlain( new CQuerySearch() );
		pPlain->m_sSearch = _T("ubuntu desktop iso");
		CHECK( pPlain->CheckValid( false ) );
		CHECK( pPlain->m_pSchema == NULL && pPlain->m_pXML == NULL );
		CEDPacket* pPacket = pPlain->ToEDPacket( FALSE, 0 );
		CHECK( pPacket != NULL );
		if ( pPacket ) pPacket->Release();
		pPacket = pPlain->ToEDPacket( TRUE, 0xFFFFFFFF );
		CHECK( pPacket != NULL );
		if ( pPacket ) pPacket->Release();
	}

	// A search with nothing to look for opens no session
	CQuerySearch* pEmpty = new CQuerySearch();
	CQuerySearchPtr pKeepEmpty( pEmpty );
	CHECK( CQuerySearch::OpenWindow( pEmpty ) == NULL );
}

static void TestBrowse()
{
	// No address: nothing to browse yet, so nothing connects
	CBrowseSession* pSession = BrowseSessions.Open( PROTOCOL_G2, NULL, FALSE, Hashes::Guid(), _T("alice") );
	CHECK( pSession != NULL );
	if ( ! pSession )
		return;
	CHECK( BrowseSessions.Find( pSession->GetID() ) == pSession );
	CHECK( pSession->GetBrowser() != NULL );
	// As CBrowseHostWnd: the address, and the nick once the host's profile came
	CHECK( pSession->GetCaption() == _T("255.255.255.255:0") );	// no address yet (INADDR_NONE)
	CHECK( pSession->IsPaused() );

	// Files arrive only during a browse (which needs the network)
	CQueryHit* pHits = MakeHit( Hashes::Guid(), _T("holiday.jpg"), 300000, 5 );
	pHits->m_pNext = MakeHit( Hashes::Guid(), _T("notes.txt"), 1200, 6 );
	CHECK( ! pSession->OnQueryHits( pHits ) );
	pHits->Delete();
	{
		CLockedMatchList pMatches( pSession->GetMatches() );
		CHECK( pMatches->m_nFiles == 0 );
	}
	CHECK( pSession->GetModified() == 0 );
	CHECK( BrowseSessions.FindBrowsing( Hashes::Guid(), IN_ADDR(), 0 ) == NULL );

	CHECK( BrowseSessions.Close( pSession->GetID() ) );
	CHECK( BrowseSessions.GetCount() == 0 );
}

static void TestChat()
{
	CSingleLock pLock( &ChatCore.m_pSection, TRUE );

	CPrivateChat* pChat = new CPrivateChat();
	CHECK( PrivateChats.Find( pChat->GetID() ) == pChat );
	CHECK( ! pChat->IsOnline() );
	CHECK( pChat->GetLastIndex() == 0 );

	// What a chat session posts to its window; the window owns the payloads
	CHECK( pChat->PostMessage( WM_CHAT_MESSAGE, 0, (LPARAM)new CChatMessage( cmtMessage, _T("bob"), _T("hello there") ) ) );
	CHECK( pChat->PostMessage( WM_CHAT_MESSAGE, 0, (LPARAM)new CChatMessage( cmtStatus, CString(), _T("bob is away") ) ) );
	CHECK( pChat->GetLastIndex() == 2 );
	CList< CPrivateChat::CLine > oLines;
	pChat->GetLines( 0, oLines );
	CHECK( oLines.GetCount() == 2 );
	if ( oLines.GetCount() == 2 )
	{
		const CPrivateChat::CLine& oFirst = oLines.GetHead();
		CHECK( oFirst.nIndex == 1 && oFirst.nType == cmtMessage && ! oFirst.bOutgoing );
		CHECK( oFirst.sFrom == _T("bob") && oFirst.sText == _T("hello there") );
		CHECK( oLines.GetTail().nType == cmtStatus );
	}
	// Only what came after a line a reader has seen
	oLines.RemoveAll();
	pChat->GetLines( 1, oLines );
	CHECK( oLines.GetCount() == 1 && oLines.GetHead().nIndex == 2 );

	// The user list
	CHECK( pChat->PostMessage( WM_CHAT_ADD_USER, 0, (LPARAM)new CChatUser( cutUser, _T("bob"), _T("Bob") ) ) );
	CHECK( pChat->PostMessage( WM_CHAT_ADD_USER, 0, (LPARAM)new CChatUser( cutUser, _T("carol") ) ) );
	CChatUser::List oUsers;
	pChat->GetUsers( oUsers );
	CHECK( oUsers.GetCount() == 2 );
	// Find( nick ) is the peer's own nick (an eDonkey chat waiting for its
	// session), not someone on the user list
	CHECK( ! pChat->Find( CString( _T("bob") ) ) );
	CHECK( pChat->Find( CString() ) );
	CHECK( pChat->PostMessage( WM_CHAT_DELETE_USER, 0, (LPARAM)new CString( _T("bob") ) ) );
	oUsers.RemoveAll();
	pChat->GetUsers( oUsers );
	CHECK( oUsers.GetCount() == 1 && oUsers.GetHead().m_sNick == _T("carol") );

	// Sending needs a session to send through
	CHECK( ! pChat->Send( _T("anyone?") ) );

	const DWORD nID = pChat->GetID();
	CHECK( PrivateChats.Close( nID ) );
	CHECK( PrivateChats.Find( nID ) == NULL );
}

int main()
{
	char szDir[] = "/tmp/shareaza-sessions-XXXXXX";
	if ( ! mkdtemp( szDir ) ) return 2;
	setenv( "HOME", szDir, 1 );
	unsetenv( "XDG_CONFIG_HOME" ); unsetenv( "XDG_DATA_HOME" ); unsetenv( "XDG_DOWNLOAD_DIR" ); unsetenv( "SHAREAZA_CONFIG" );
	theApp.m_fnLog = []( WORD, const CString& ) {};

	Settings.Load();
	theApp.m_bClosing = true;		// CNetwork::Connect stays offline
	CHECK( SchemaCache.Load() >= 46 );	// SHAREAZA_DATA_DIR: the source tree
	VendorCache.Load();

	TestSearch();
	TestBrowse();
	TestChat();

	SchemaCache.Clear();
	std::string sCommand = std::string( "rm -rf " ) + szDir;
	if ( system( sCommand.c_str() ) != 0 ) printf( "could not remove %s\n", szDir );

	printf( "sessions: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
