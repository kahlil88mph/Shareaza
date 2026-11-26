// CTlsClient and the certificate checks over OpenSSL (linux/engine/TlsLinux.cpp)
// against an OpenSSL server in the same process. The two sides talk through
// memory: nothing touches the network. A test authority made here is the only
// trusted root (SSL_CERT_FILE), so every certificate problem can be produced:
// expired, the wrong name, an untrusted issuer, a weak key. TlsTest (run by
// tools/tls-local-test.sh) covers the socket-level cases.

#include "TlsClient.h"
#include "TlsVerify.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

namespace
{
	struct Identity
	{
		EVP_PKEY*	pKey = NULL;
		X509*		pCert = NULL;
		~Identity() { EVP_PKEY_free( pKey ); X509_free( pCert ); }
	};

	void AddExtension(X509* pCert, X509* pIssuer, int nNid, const char* pszValue)
	{
		X509V3_CTX oCtx;
		X509V3_set_ctx_nodb( &oCtx );
		X509V3_set_ctx( &oCtx, pIssuer, pCert, NULL, NULL, 0 );
		X509_EXTENSION* pExt = X509V3_EXT_conf_nid( NULL, &oCtx, nNid, pszValue );
		X509_add_ext( pCert, pExt, -1 );
		X509_EXTENSION_free( pExt );
	}

	// A certificate for pszName (CN, and the subjectAltName pszSan), issued by
	// pIssuer (self-signed if NULL), valid from nFrom to nTo days from now.
	void Make(Identity& o, const char* pszName, const char* pszSan, const Identity* pIssuer, bool bCA,
		long nFrom = -1, long nTo = 30, int nRsaBits = 0)
	{
		static long s_nSerial = 1;
		o.pKey = nRsaBits ? EVP_RSA_gen( nRsaBits ) : EVP_EC_gen( "P-256" );
		o.pCert = X509_new();
		X509_set_version( o.pCert, X509_VERSION_3 );
		ASN1_INTEGER_set( X509_get_serialNumber( o.pCert ), ++s_nSerial );
		X509_gmtime_adj( X509_getm_notBefore( o.pCert ), nFrom * 86400 );
		X509_gmtime_adj( X509_getm_notAfter( o.pCert ), nTo * 86400 );
		X509_set_pubkey( o.pCert, o.pKey );
		X509_NAME* pName = X509_NAME_new();		// OpenSSL 4: the subject is const once set
		X509_NAME_add_entry_by_txt( pName, "CN", MBSTRING_ASC, reinterpret_cast< const unsigned char* >( pszName ), -1, -1, 0 );
		X509_set_subject_name( o.pCert, pName );
		X509_NAME_free( pName );
		X509* pIssuerCert = pIssuer ? pIssuer->pCert : o.pCert;
		X509_set_issuer_name( o.pCert, X509_get_subject_name( pIssuerCert ) );
		if ( bCA )
		{
			AddExtension( o.pCert, pIssuerCert, NID_basic_constraints, "critical,CA:TRUE" );
			AddExtension( o.pCert, pIssuerCert, NID_key_usage, "critical,keyCertSign,cRLSign" );
		}
		else
		{
			AddExtension( o.pCert, pIssuerCert, NID_basic_constraints, "CA:FALSE" );
			AddExtension( o.pCert, pIssuerCert, NID_ext_key_usage, "serverAuth" );
			if ( pszSan )
				AddExtension( o.pCert, pIssuerCert, NID_subject_alt_name, pszSan );
		}
		AddExtension( o.pCert, pIssuerCert, NID_subject_key_identifier, "hash" );
		if ( pIssuer )
			AddExtension( o.pCert, pIssuerCert, NID_authority_key_identifier, "keyid" );
		X509_sign( o.pCert, pIssuer ? pIssuer->pKey : o.pKey, EVP_sha256() );
	}

	// The server side of one session, in memory.
	struct Server
	{
		SSL_CTX*	pCtx;
		SSL*		pSsl;
		BIO*		pIn;
		BIO*		pOut;

		Server(const Identity& oLeaf, const Identity* pIntermediate = NULL, int nMaxVersion = 0)
		{
			pCtx = SSL_CTX_new( TLS_server_method() );
			SSL_CTX_set_security_level( pCtx, 0 );		// serve weak keys too: the client judges them
			if ( nMaxVersion )
				SSL_CTX_set_max_proto_version( pCtx, nMaxVersion );
			SSL_CTX_use_certificate( pCtx, oLeaf.pCert );
			SSL_CTX_use_PrivateKey( pCtx, oLeaf.pKey );
			if ( pIntermediate )
				SSL_CTX_add1_chain_cert( pCtx, pIntermediate->pCert );
			pSsl = SSL_new( pCtx );
			pIn = BIO_new( BIO_s_mem() );
			pOut = BIO_new( BIO_s_mem() );
			BIO_set_mem_eof_return( pIn, -1 );
			SSL_set_bio( pSsl, pIn, pOut );
			SSL_set_accept_state( pSsl );
		}
		~Server() { SSL_free( pSsl ); SSL_CTX_free( pCtx ); }

		void Feed(const std::vector<BYTE>& o)
		{
			if ( ! o.empty() )
				BIO_write( pIn, o.data(), static_cast< int >( o.size() ) );
		}
		std::vector<BYTE> Take()
		{
			std::vector<BYTE> o;
			char* p = NULL;
			const long n = BIO_get_mem_data( pOut, &p );
			if ( n > 0 )
				o.assign( p, p + n );
			BIO_reset( pOut );
			return o;
		}
		std::string Read()
		{
			std::string s;
			char p[ 4096 ];
			int n;
			while ( ( n = SSL_read( pSsl, p, sizeof( p ) ) ) > 0 )
				s.append( p, n );
			return s;
		}
	};

	// Runs the handshake to its end: the server's flights go to Handshake()
	// whole. The last result of Handshake().
	TlsResult RunHandshake(CTlsClient& c, Server& s)
	{
		std::vector<BYTE> oSend;
		TlsResult nResult = c.Start( oSend );
		for ( int i = 0 ; i < 20 && nResult == TlsResult::NeedMore ; ++i )
		{
			s.Feed( oSend );
			oSend.clear();
			SSL_do_handshake( s.pSsl );
			const std::vector<BYTE> oIn = s.Take();
			nResult = c.Handshake( oIn.data(), oIn.size(), oSend );
		}
		// The client's last flight (its Finished) completes the server's side
		s.Feed( oSend );
		SSL_do_handshake( s.pSsl );
		return nResult;
	}

	std::string g_sRootFile;
	Identity g_oRoot, g_oIntermediate, g_oOtherRoot;

	TlsCertProblem ManualProblem(const Identity& oLeaf, const wchar_t* pszHost, const Identity* pIntermediate = NULL)
	{
		Server s( oLeaf, pIntermediate );
		CTlsClient c( TlsCred::Manual, pszHost );
		if ( RunHandshake( c, s ) != TlsResult::Done || ! c.PeerCertificate() )
			return TlsCertProblem::Unverifiable;
		return VerifyServerCertificate( c.PeerCertificate(), pszHost );
	}

	SECURITY_STATUS ValidatingStatus(const Identity& oLeaf, const wchar_t* pszHost, const Identity* pIntermediate = NULL)
	{
		Server s( oLeaf, pIntermediate );
		CTlsClient c( TlsCred::Validating, pszHost );
		const TlsResult nResult = RunHandshake( c, s );
		if ( nResult == TlsResult::Done )
			return c.IsAccepted() ? SEC_E_OK : SEC_E_INTERNAL_ERROR;
		return nResult == TlsResult::Failed ? c.LastStatus() : SEC_E_INTERNAL_ERROR;
	}
}

static void TestValidCertificate()
{
	Identity oLeaf;
	Make( oLeaf, "good.test", "DNS:good.test,DNS:*.wild.test", &g_oRoot, false );

	Server s( oLeaf );
	CTlsClient c( TlsCred::Validating, L"good.test" );
	CHECK( RunHandshake( c, s ) == TlsResult::Done );
	CHECK( c.IsEstablished() && c.IsHandshakeComplete() && c.IsAccepted() );
	CHECK( c.IsTls13() && c.Protocol() == SP_PROT_TLS1_3_CLIENT );
	CHECK( c.PeerCertificate() != NULL );
	CHECK( std::string( SSL_get_servername( s.pSsl, TLSEXT_NAMETYPE_host_name ) ? SSL_get_servername( s.pSsl, TLSEXT_NAMETYPE_host_name ) : "" ) == "good.test" );

	// The fingerprint is the SHA-256 of the certificate's DER encoding
	unsigned char pHash[ 32 ];
	unsigned int nHash = 0;
	X509_digest( oLeaf.pCert, EVP_sha256(), pHash, &nHash );
	wchar_t szHex[ 65 ] = {};
	for ( unsigned i = 0 ; i < nHash ; ++i )
		swprintf( szHex + i * 2, 3, L"%02X", pHash[ i ] );
	CHECK( CertFingerprintSha256( c.PeerCertificate() ) == szHex );
	CHECK( VerifyServerCertificate( c.PeerCertificate(), L"good.test" ) == TlsCertProblem::None );
	CHECK( VerifyServerCertificate( c.PeerCertificate(), L"GOOD.test" ) == TlsCertProblem::None );
	CHECK( VerifyServerCertificate( c.PeerCertificate(), L"bad.test" ) == TlsCertProblem::WrongName );
	CHECK( VerifyServerCertificate( c.PeerCertificate(), L"" ) == TlsCertProblem::Unverifiable );

	// Application data both ways
	std::vector<BYTE> oSend, oPlain;
	const std::vector<BYTE> oTickets = s.Take();		// sent once the client's Finished arrived
	CHECK( c.Decrypt( oTickets.data(), oTickets.size(), oPlain, oSend ) == TlsResult::NeedMore );
	CHECK( c.PostHandshakeMessages() >= 1 );
	s.Feed( oSend );
	oSend.clear();
	const std::string sRequest = "GET / HTTP/1.1\r\n\r\n";
	CHECK( c.Encrypt( reinterpret_cast< const BYTE* >( sRequest.data() ), sRequest.size(), oSend ) == TlsResult::Ok );
	s.Feed( oSend );
	oSend.clear();
	CHECK( s.Read() == sRequest );

	std::string sBig( 100000, 'x' );
	for ( size_t i = 0 ; i < sBig.size() ; ++i )
		sBig[ i ] = static_cast< char >( i % 251 );
	CHECK( SSL_write( s.pSsl, sBig.data(), static_cast< int >( sBig.size() ) ) == static_cast< int >( sBig.size() ) );
	const std::vector<BYTE> oRecords = s.Take();
	// Fed one byte at a time, as a slow link delivers it
	TlsResult nResult = TlsResult::NeedMore;
	for ( size_t i = 0 ; i < oRecords.size() && nResult != TlsResult::Failed ; ++i )
		nResult = c.Decrypt( &oRecords[ i ], 1, oPlain, oSend );
	CHECK( nResult != TlsResult::Failed );
	CHECK( std::string( oPlain.begin(), oPlain.end() ) == sBig );

	// The certificate outlives the session for a job that duplicated it
	PCCERT_CONTEXT pCopy = CertDuplicateCertificateContext( c.PeerCertificate() );

	// close_notify from the server: Closed, and stays so
	SSL_shutdown( s.pSsl );
	const std::vector<BYTE> oClose = s.Take();
	oPlain.clear();
	CHECK( c.Decrypt( oClose.data(), oClose.size(), oPlain, oSend ) == TlsResult::Closed );
	CHECK( c.Decrypt( NULL, 0, oPlain, oSend ) == TlsResult::Closed );
	CHECK( c.IsHandshakeComplete() && ! c.IsEstablished() );
	oSend.clear();
	c.Shutdown( oSend );
	CHECK( ! oSend.empty() && oSend[ 0 ] == 0x17 );	// TLS 1.3 hides the alert in an application record
	std::vector<BYTE> oMore;
	c.Shutdown( oMore );
	CHECK( oMore.empty() );								// once
	CHECK( c.Encrypt( reinterpret_cast< const BYTE* >( "x" ), 1, oMore ) == TlsResult::Closed );

	CHECK( CertFingerprintSha256( pCopy ) == szHex );
	// (c and pCopy both release it; ASan reports a double free or a leak)
	CertFreeCertificateContext( pCopy );
}

static void TestClientShutdown()
{
	Identity oLeaf;
	Make( oLeaf, "good.test", "DNS:good.test", &g_oRoot, false );
	Server s( oLeaf, NULL, TLS1_2_VERSION );
	CTlsClient c( TlsCred::Validating, L"good.test" );
	CHECK( RunHandshake( c, s ) == TlsResult::Done );
	CHECK( c.Protocol() == SP_PROT_TLS1_2_CLIENT && ! c.IsTls13() );
	std::vector<BYTE> oSend, oPlain;
	CHECK( c.Decrypt( NULL, 0, oPlain, oSend ) == TlsResult::NeedMore );
	c.Shutdown( oSend );
	CHECK( oSend.size() > 5 && oSend[ 0 ] == 0x15 );	// an alert record: close_notify
	s.Feed( oSend );
	char b;
	CHECK( SSL_read( s.pSsl, &b, 1 ) <= 0 && SSL_get_error( s.pSsl, 0 ) == SSL_ERROR_ZERO_RETURN );
	oSend.clear();
	CHECK( c.Encrypt( reinterpret_cast< const BYTE* >( "x" ), 1, oSend ) == TlsResult::Closed );
	CHECK( oSend.empty() );
}

static void TestProblems()
{
	Identity oExpired, oNotYet, oWrongName, oUntrusted, oChained, oNoSan, oAddress, oWeak, oWildcard;
	Make( oExpired, "good.test", "DNS:good.test", &g_oRoot, false, -30, -1 );
	Make( oNotYet, "good.test", "DNS:good.test", &g_oRoot, false, 2, 30 );
	Make( oWrongName, "other.test", "DNS:other.test", &g_oRoot, false );
	Make( oUntrusted, "good.test", "DNS:good.test", &g_oOtherRoot, false );
	Make( oChained, "good.test", "DNS:good.test", &g_oIntermediate, false );
	Make( oNoSan, "good.test", NULL, &g_oRoot, false );		// a name only in the CN still matches, as on Windows
	Make( oAddress, "127.0.0.1", "IP:127.0.0.1,IP:::1", &g_oRoot, false );
	Make( oWeak, "good.test", "DNS:good.test", &g_oRoot, false, -1, 30, 1024 );
	Make( oWildcard, "wild", "DNS:*.wild.test,DNS:w*.part.test", &g_oRoot, false );

	// What a Validating handshake reports
	CHECK( ValidatingStatus( oExpired, L"good.test" ) == SEC_E_CERT_EXPIRED );
	CHECK( ValidatingStatus( oNotYet, L"good.test" ) == SEC_E_CERT_EXPIRED );
	CHECK( ValidatingStatus( oWrongName, L"good.test" ) == SEC_E_WRONG_PRINCIPAL );
	CHECK( ValidatingStatus( oUntrusted, L"good.test" ) == SEC_E_UNTRUSTED_ROOT );
	CHECK( ValidatingStatus( g_oOtherRoot, L"good.test" ) == SEC_E_UNTRUSTED_ROOT );	// self-signed
	CHECK( ValidatingStatus( oChained, L"good.test" ) == SEC_E_UNTRUSTED_ROOT );		// intermediate not sent
	CHECK( ValidatingStatus( oChained, L"good.test", &g_oIntermediate ) == SEC_E_OK );
	CHECK( ValidatingStatus( oAddress, L"127.0.0.1" ) == SEC_E_OK );
	CHECK( ValidatingStatus( oAddress, L"::1" ) == SEC_E_OK );
	CHECK( ValidatingStatus( oAddress, L"127.0.0.2" ) == SEC_E_WRONG_PRINCIPAL );
	CHECK( ProblemFromStatus( ValidatingStatus( oWeak, L"good.test" ) ) == TlsCertProblem::Other );
	CHECK( ValidatingStatus( oWildcard, L"a.wild.test" ) == SEC_E_OK );
	CHECK( ValidatingStatus( oWildcard, L"a.b.wild.test" ) == SEC_E_WRONG_PRINCIPAL );
	CHECK( ValidatingStatus( oWildcard, L"wx.part.test" ) == SEC_E_WRONG_PRINCIPAL );	// no partial wildcards

	// The same certificates through a Manual session and VerifyServerCertificate
	CHECK( ManualProblem( oExpired, L"good.test" ) == TlsCertProblem::Expired );
	CHECK( ManualProblem( oNotYet, L"good.test" ) == TlsCertProblem::Expired );
	CHECK( ManualProblem( oWrongName, L"good.test" ) == TlsCertProblem::WrongName );
	CHECK( ManualProblem( oUntrusted, L"good.test" ) == TlsCertProblem::Untrusted );
	CHECK( ManualProblem( oChained, L"good.test" ) == TlsCertProblem::Untrusted );
	CHECK( ManualProblem( oChained, L"good.test", &g_oIntermediate ) == TlsCertProblem::None );
	CHECK( ManualProblem( oAddress, L"127.0.0.1" ) == TlsCertProblem::None );
	CHECK( ManualProblem( oWeak, L"good.test" ) == TlsCertProblem::Other );
	CHECK( ManualProblem( oWildcard, L"wx.part.test" ) == TlsCertProblem::WrongName );
	CHECK( ManualProblem( oNoSan, L"good.test" ) == ProblemFromStatus( ValidatingStatus( oNoSan, L"good.test" ) ) );

	// A Manual session takes any certificate, and no SNI goes to an address
	{
		Server s( oAddress );
		CTlsClient c( TlsCred::Manual, L"127.0.0.1" );
		CHECK( RunHandshake( c, s ) == TlsResult::Done );
		CHECK( ! c.IsAccepted() );
		CHECK( SSL_get_servername( s.pSsl, TLSEXT_NAMETYPE_host_name ) == NULL );
		std::vector<BYTE> oSend, oPlain;
		CHECK( c.Decrypt( NULL, 0, oPlain, oSend ) == TlsResult::Failed );
		CHECK( c.LastStatus() == SEC_E_CERT_UNKNOWN );
	}
	{
		Server s( oUntrusted );
		CTlsClient c( TlsCred::Manual, L"good.test" );
		CHECK( RunHandshake( c, s ) == TlsResult::Done );
		c.Accept();
		std::vector<BYTE> oSend, oPlain;
		CHECK( c.Decrypt( NULL, 0, oPlain, oSend ) == TlsResult::NeedMore );
		CHECK( c.Encrypt( reinterpret_cast< const BYTE* >( "hi" ), 2, oSend ) == TlsResult::Ok );
		s.Feed( oSend );
		CHECK( s.Read() == "hi" );
	}
}

static void TestBrokenInput()
{
	Identity oLeaf;
	Make( oLeaf, "good.test", "DNS:good.test", &g_oRoot, false );
	Server s( oLeaf );
	CTlsClient c( TlsCred::Validating, L"good.test" );
	CHECK( RunHandshake( c, s ) == TlsResult::Done );
	std::vector<BYTE> oSend, oPlain;
	c.Decrypt( NULL, 0, oPlain, oSend );

	// A record whose authentication fails
	CHECK( SSL_write( s.pSsl, "secret", 6 ) == 6 );
	std::vector<BYTE> oRecord = s.Take();
	oRecord.back() ^= 0x01;
	CHECK( c.Decrypt( oRecord.data(), oRecord.size(), oPlain, oSend ) == TlsResult::Failed );
	CHECK( c.LastStatus() == SEC_E_DECRYPT_FAILURE );
	CHECK( oPlain.empty() );
	CHECK( c.Decrypt( NULL, 0, oPlain, oSend ) == TlsResult::Failed );

	// Garbage instead of a ServerHello
	CTlsClient d( TlsCred::Manual, L"good.test" );
	oSend.clear();
	CHECK( d.Start( oSend ) == TlsResult::NeedMore );
	const BYTE pJunk[] = { 0x16, 0x03, 0x03, 0x00, 0x04, 0xFF, 0xFF, 0xFF, 0xFF };
	CHECK( d.Handshake( pJunk, sizeof( pJunk ), oSend ) == TlsResult::Failed );
	CHECK( d.LastStatus() != SEC_E_OK );
	CHECK( ProblemFromStatus( d.LastStatus() ) == TlsCertProblem::None );

	// More than a megabyte that never forms a record fails the session
	CTlsClient e( TlsCred::Manual, L"good.test" );
	oSend.clear();
	CHECK( e.Start( oSend ) == TlsResult::NeedMore );
	const BYTE pHeader[] = { 0x16, 0x03, 0x03 };
	CHECK( e.Handshake( pHeader, sizeof( pHeader ), oSend ) == TlsResult::NeedMore );
	std::vector<BYTE> oFlood( 1024 * 1024, 0 );
	CHECK( e.Handshake( oFlood.data(), oFlood.size(), oSend ) == TlsResult::Failed );
}

int main()
{
	// The only trusted root: the test authority
	char szDir[] = "/tmp/shareaza-tls-XXXXXX";
	if ( ! mkdtemp( szDir ) ) return 2;
	Make( g_oRoot, "Shareaza Test Root", NULL, NULL, true, -1, 3650 );
	Make( g_oIntermediate, "Shareaza Test Intermediate", NULL, &g_oRoot, true, -1, 3650 );
	Make( g_oOtherRoot, "good.test", "DNS:good.test", NULL, false );
	g_sRootFile = std::string( szDir ) + "/root.pem";
	FILE* f = fopen( g_sRootFile.c_str(), "w" );
	if ( ! f ) return 2;
	PEM_write_X509( f, g_oRoot.pCert );
	fclose( f );
	setenv( "SSL_CERT_FILE", g_sRootFile.c_str(), 1 );
	setenv( "SSL_CERT_DIR", szDir, 1 );

	CHECK( CTlsClient::Startup() );
	TestValidCertificate();
	TestClientShutdown();
	TestProblems();
	TestBrokenInput();
	CTlsClient::Cleanup();

	remove( g_sRootFile.c_str() );
	rmdir( szDir );
	printf( "tls: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
