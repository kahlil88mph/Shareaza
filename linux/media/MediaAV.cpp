//
// MediaAV.cpp (Linux engine host): audio and video files through FFmpeg:
// their pictures (cover art or a frame) and their metadata. Stands in for the
// MediaImageServices and MediaLibraryBuilder plugins (DirectShow) and for the
// Windows property store, which the Windows build reads first.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "Media.h"

#include <cctype>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/log.h>
#include <libswscale/swscale.h>
}

namespace media {

namespace {

void Quiet()
{
	static const bool done = ( av_log_set_level( AV_LOG_QUIET ), true );
	(void)done;
}

struct Input
{
	AVFormatContext* fmt = NULL;
	~Input() { if ( fmt ) avformat_close_input( &fmt ); }

	bool Open(const std::string& path)
	{
		Quiet();
		if ( avformat_open_input( &fmt, path.c_str(), NULL, NULL ) < 0 )
		{
			fmt = NULL;
			return false;
		}
		return avformat_find_stream_info( fmt, NULL ) >= 0;
	}

	// The cover art, if any: a picture stored as a one-packet stream.
	int CoverStream() const
	{
		for ( unsigned i = 0; i < fmt->nb_streams; ++i )
			if ( ( fmt->streams[ i ]->disposition & AV_DISPOSITION_ATTACHED_PIC ) &&
				 fmt->streams[ i ]->attached_pic.size > 0 )
				return (int)i;
		return -1;
	}

	// The main video stream, not counting cover art.
	int VideoStream() const
	{
		int best = av_find_best_stream( fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0 );
		if ( best >= 0 && ! ( fmt->streams[ best ]->disposition & AV_DISPOSITION_ATTACHED_PIC ) )
			return best;
		for ( unsigned i = 0; i < fmt->nb_streams; ++i )
			if ( fmt->streams[ i ]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
				 ! ( fmt->streams[ i ]->disposition & AV_DISPOSITION_ATTACHED_PIC ) )
				return (int)i;
		return -1;
	}
};

struct Decoder
{
	AVCodecContext* ctx = NULL;
	AVFrame* frame = av_frame_alloc();
	AVPacket* packet = av_packet_alloc();
	~Decoder()
	{
		avcodec_free_context( &ctx );
		av_frame_free( &frame );
		av_packet_free( &packet );
	}

	bool Open(const AVCodecParameters* par)
	{
		const AVCodec* codec = avcodec_find_decoder( par->codec_id );
		if ( ! codec || ! frame || ! packet )
			return false;
		ctx = avcodec_alloc_context3( codec );
		if ( ! ctx || avcodec_parameters_to_context( ctx, par ) < 0 )
			return false;
		ctx->thread_count = 1;
		return avcodec_open2( ctx, codec, NULL ) >= 0;
	}
};

bool Convert(const AVFrame* frame, Image& image)
{
	if ( frame->width <= 0 || frame->height <= 0 ||
		 (uint64_t)frame->width * frame->height > MaxPixels )
		return false;
	SwsContext* sws = sws_getContext( frame->width, frame->height, (AVPixelFormat)frame->format,
		frame->width, frame->height, AV_PIX_FMT_RGB24, SWS_BILINEAR, NULL, NULL, NULL );
	if ( ! sws )
		return false;
	image.width = frame->width;
	image.height = frame->height;
	image.components = 3;
	image.bitsPerPixel = 24;
	// Room for swscale's vector writes past the last row.
	image.pixels.assign( image.Pitch() * image.height + 64, 0 );
	uint8_t* dst[ 4 ] = { image.pixels.data(), NULL, NULL, NULL };
	int dstStride[ 4 ] = { (int)image.Pitch(), 0, 0, 0 };
	const int rows = sws_scale( sws, frame->data, frame->linesize, 0, frame->height, dst, dstStride );
	sws_freeContext( sws );
	image.pixels.resize( image.Pitch() * image.height );
	return rows == frame->height;
}

std::string Tag(const AVDictionary* a, const AVDictionary* b, const char* key)
{
	const AVDictionaryEntry* e = av_dict_get( a, key, NULL, 0 );
	if ( ! e && b ) e = av_dict_get( b, key, NULL, 0 );
	if ( ! e || ! e->value ) return std::string();
	std::string value( e->value );
	while ( ! value.empty() && isspace( (unsigned char)value.back() ) ) value.pop_back();
	size_t start = 0;
	while ( start < value.size() && isspace( (unsigned char)value[ start ] ) ) ++start;
	return value.substr( start );
}

void Add(Attributes& attrs, const char* name, const std::string& value)
{
	if ( ! value.empty() )
		attrs.emplace_back( name, value );
}

std::string Format(const char* format, double value)
{
	char buffer[ 64 ];
	snprintf( buffer, sizeof( buffer ), format, value );
	return buffer;
}

// "3/12" -> "3"
std::string Number(const std::string& value)
{
	size_t n = 0;
	while ( n < value.size() && isdigit( (unsigned char)value[ n ] ) ) ++n;
	return n && value.substr( 0, n ).find_first_not_of( '0' ) != std::string::npos ? value.substr( 0, n ) : std::string();
}

// "2003-05-01" -> "2003"
std::string Year(const std::string& value)
{
	if ( value.size() >= 4 && isdigit( (unsigned char)value[ 0 ] ) && isdigit( (unsigned char)value[ 1 ] ) &&
		 isdigit( (unsigned char)value[ 2 ] ) && isdigit( (unsigned char)value[ 3 ] ) &&
		 ( value.size() == 4 || ! isdigit( (unsigned char)value[ 4 ] ) ) )
		return value.substr( 0, 4 );
	return std::string();
}

std::string CodecName(const AVFormatContext* fmt, const AVCodecParameters* par)
{
	// AVI names its codec with a FourCC (XVID, DIVX), as Windows shows it.
	const uint32_t tag = par->codec_tag;
	if ( tag && strstr( fmt->iformat->name, "avi" ) )
	{
		char fourcc[ 5 ] = { (char)( tag & 0xFF ), (char)( ( tag >> 8 ) & 0xFF ),
			(char)( ( tag >> 16 ) & 0xFF ), (char)( tag >> 24 ), 0 };
		bool printable = true;
		for ( int i = 0; i < 4; ++i )
			printable &= isalnum( (unsigned char)fourcc[ i ] ) || fourcc[ i ] == ' ';
		if ( printable )
		{
			std::string s( fourcc );
			while ( ! s.empty() && s.back() == ' ' ) s.pop_back();
			for ( char& c : s ) c = (char)toupper( (unsigned char)c );
			return s;
		}
	}
	std::string name = avcodec_get_name( par->codec_id );
	if ( name == "none" || name.compare( 0, 7, "unknown" ) == 0 )
		return std::string();
	for ( char& c : name ) c = (char)toupper( (unsigned char)c );
	return name;
}

} // namespace

bool GrabPicture(const std::string& path, bool scanOnly, Image& image)
{
	Input in;
	if ( ! in.Open( path ) )
		return false;

	const int cover = in.CoverStream();
	const int index = cover >= 0 ? cover : in.VideoStream();
	if ( index < 0 )
		return false;
	AVStream* stream = in.fmt->streams[ index ];
	const AVCodecParameters* par = stream->codecpar;

	if ( scanOnly )
	{
		image.width = par->width;
		image.height = par->height;
		image.components = 3;
		image.bitsPerPixel = 24;
		return image.width > 0 && image.height > 0;
	}

	Decoder dec;
	if ( ! dec.Open( par ) )
		return false;

	if ( cover >= 0 )
	{
		if ( av_packet_ref( dec.packet, &stream->attached_pic ) < 0 ||
			 avcodec_send_packet( dec.ctx, dec.packet ) < 0 )
			return false;
		avcodec_send_packet( dec.ctx, NULL );
		return avcodec_receive_frame( dec.ctx, dec.frame ) >= 0 && Convert( dec.frame, image );
	}

	// A frame a tenth of the way in (the key frame before it), past any
	// black opening; from the start if that cannot be found.
	if ( in.fmt->duration > 0 )
		av_seek_frame( in.fmt, -1, in.fmt->duration / 10, AVSEEK_FLAG_BACKWARD );

	for ( int packets = 0; packets < 2000; ++packets )
	{
		const int read = av_read_frame( in.fmt, dec.packet );
		if ( read < 0 )
		{
			avcodec_send_packet( dec.ctx, NULL );	// the end: drain the decoder
			return avcodec_receive_frame( dec.ctx, dec.frame ) >= 0 && Convert( dec.frame, image );
		}
		if ( dec.packet->stream_index == index )
		{
			const int sent = avcodec_send_packet( dec.ctx, dec.packet );
			av_packet_unref( dec.packet );
			if ( sent < 0 && sent != AVERROR( EAGAIN ) )
				continue;
			if ( avcodec_receive_frame( dec.ctx, dec.frame ) >= 0 )
				return Convert( dec.frame, image );
		}
		else
			av_packet_unref( dec.packet );
	}
	return false;
}

std::string ReadMediaInfo(const std::string& path, Attributes& attrs)
{
	attrs.clear();
	Input in;
	if ( ! in.Open( path ) )
		return std::string();
	const AVFormatContext* fmt = in.fmt;
	const double seconds = fmt->duration > 0 ? (double)fmt->duration / AV_TIME_BASE : 0;

	const int video = in.VideoStream();
	const int audio = av_find_best_stream( in.fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0 );

	if ( video >= 0 )
	{
		const AVStream* st = fmt->streams[ video ];
		const AVCodecParameters* par = st->codecpar;
		const AVDictionary* tags = fmt->metadata;
		if ( par->width > 0 && par->height > 0 )
		{
			Add( attrs, "width", std::to_string( par->width ) );
			Add( attrs, "height", std::to_string( par->height ) );
		}
		Add( attrs, "codec", CodecName( fmt, par ) );
		AVRational rate = st->avg_frame_rate.num && st->avg_frame_rate.den ? st->avg_frame_rate : st->r_frame_rate;
		if ( rate.num > 0 && rate.den > 0 && av_q2d( rate ) < 1000 )
			Add( attrs, "frameRate", Format( "%.2f", av_q2d( rate ) ) );
		if ( seconds > 0 )
			Add( attrs, "minutes", Format( "%.3f", seconds / 60 ) );
		Add( attrs, "title", Tag( tags, st->metadata, "title" ) );
		Add( attrs, "artist", Tag( tags, st->metadata, "artist" ) );
		Add( attrs, "year", Year( Tag( tags, st->metadata, "date" ) ) );
		Add( attrs, "description", Tag( tags, st->metadata, "comment" ) );
		Add( attrs, "copyright", Tag( tags, st->metadata, "copyright" ) );
		Add( attrs, "genre", Tag( tags, st->metadata, "genre" ) );
		return "video";
	}

	if ( audio >= 0 )
	{
		const AVStream* st = fmt->streams[ audio ];
		const AVCodecParameters* par = st->codecpar;
		// Ogg and Opus keep their tags on the stream, the rest on the file.
		const AVDictionary* tags = fmt->metadata;
		const AVDictionary* more = st->metadata;
		if ( seconds >= 1 )
			Add( attrs, "seconds", std::to_string( (long)( seconds + 0.5 ) ) );
		const int64_t bitrate = par->bit_rate > 0 ? par->bit_rate : fmt->bit_rate;
		if ( bitrate >= 1000 )
			Add( attrs, "bitrate", std::to_string( (long)( ( bitrate + 500 ) / 1000 ) ) );
		if ( par->sample_rate > 0 )
			Add( attrs, "sampleRate", std::to_string( par->sample_rate ) );
		if ( par->ch_layout.nb_channels > 0 )
			Add( attrs, "channels", std::to_string( par->ch_layout.nb_channels ) );
		Add( attrs, "title", Tag( tags, more, "title" ) );
		Add( attrs, "artist", Tag( tags, more, "artist" ) );
		Add( attrs, "album", Tag( tags, more, "album" ) );
		Add( attrs, "albumArtist", Tag( tags, more, "album_artist" ) );
		Add( attrs, "genre", Tag( tags, more, "genre" ) );
		Add( attrs, "track", Number( Tag( tags, more, "track" ) ) );
		Add( attrs, "disc", Number( Tag( tags, more, "disc" ) ) );
		std::string year = Year( Tag( tags, more, "date" ) );
		if ( year.empty() ) year = Year( Tag( tags, more, "year" ) );
		Add( attrs, "year", year );
		Add( attrs, "composer", Tag( tags, more, "composer" ) );
		Add( attrs, "performer", Tag( tags, more, "performer" ) );
		Add( attrs, "copyright", Tag( tags, more, "copyright" ) );
		Add( attrs, "publisher", Tag( tags, more, "publisher" ) );
		Add( attrs, "encodedby", Tag( tags, more, "encoded_by" ) );
		Add( attrs, "encoder", Tag( tags, more, "encoder" ) );
		Add( attrs, "description", Tag( tags, more, "comment" ) );
		return "audio";
	}

	return std::string();
}

} // namespace media
