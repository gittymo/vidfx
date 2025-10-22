/*  vidfx.c
    Video effects using the libav libraries.
    (C)2025 Morgan Evans */

#include <ffmpeg/libavformat/avformat.h>
#include <ffmpeg/libavcodec/avcodec.h>
#include <ffmpeg/libavutil/imgutils.h>
#include <ffmpeg/libavutil/frame.h>

#include <stdlib.h>
#include <stdbool.h>

typedef enum VFERROR {
    VFERROR_NONE = 0,
    VFERROR_FILE_MISSING = 1,
    VFERROR_NO_STREAM_INFO = 2,
    VFERROR_NO_USABLE_STREAMS = 3,
    VFERROR_NO_DECODER = 4,
    VFERROR_NO_CODEC_CONTEXT = 5,
    VFERROR_NO_CODEC = 6,
    VFERROR_NO_MEMORY = 255,
    VFERROR_FRAME_HANDLER_FAILED = 256
} VFERROR;

typedef enum VFSTREAMTYPE {
    VFSTREAMTYPE_UNKNOWN = 0,
    VFSTREAMTYPE_AUDIO = 1,
    VFSTREAMTYPE_VIDEO = 2,
    VFSTREAMTYPE_SUBTITLES = 3
} VFSTREAMTYPE;

struct VIDEOFILESTREAM;

typedef struct VIDEOFILE {
    struct VIDEOFILESTREAM ** streams;
    size_t streams_count;
    VFERROR error;
    AVFormatContext * format_context;
    AVPacket * packet;
} VIDEOFILE;

typedef struct VIDEOFILESTREAM {
    VFSTREAMTYPE type;
    bool isOpen;
    VIDEOFILE * parent;
    AVCodecContext * codec_context;
    AVCodec * codec;
    int index;
    AVFrame * frame;
    bool (*FrameHandler)(struct VIDEOFILESTREAM * vfs);
} VIDEOFILESTREAM;

void FreeVideoFile(VIDEOFILE * video_file, bool free_all);

void _VideoFileAddStream(VIDEOFILE * video_file, int stream_index);

void _VideoFileOpenStream(VIDEOFILESTREAM * video_file_stream);

void _VideoFileFreeStream(VIDEOFILESTREAM * video_file_stream);

VIDEOFILE * OpenVideoFile(const char * filepath)
{
    VIDEOFILE * video_file = NULL;
    if (!filepath || filepath[0] == 0) return NULL;

    video_file = (VIDEOFILE *) calloc(1, sizeof(VIDEOFILE));
    if (!video_file) goto failed;
    else {
        video_file->error = VFERROR_NONE;
    }
    
    // Reserve memory for the video stream data structure pointers.
    video_file->streams = (VIDEOFILESTREAM **) calloc(8, sizeof(VIDEOFILESTREAM *));
    if (!video_file->streams) {
        video_file->error = VFERROR_NO_MEMORY;
        goto failed;
    } else {
        video_file->streams_count = 0;
    }

    // Open the input file and get the format context.
    if (avformat_open_input(&video_file->format_context, filepath, NULL, NULL) < 0) {
        video_file->error = VFERROR_FILE_MISSING;
        goto failed;
    }

    // Get stream information.
    if (avformat_find_stream_info(video_file->format_context, NULL) < 0) {
        video_file->error = VFERROR_NO_STREAM_INFO;
        goto failed;
    }

    // Create data structures for all stream of types we're interested in.
    for (unsigned int i = 0; i < video_file->format_context->nb_streams; i++) {
        switch (video_file->format_context->streams[i]->codecpar->codec_type) {
            case AVMEDIA_TYPE_VIDEO:
            case AVMEDIA_TYPE_AUDIO:
            case AVMEDIA_TYPE_SUBTITLE: {
                _VideoFileAddStream(video_file, i);
                if (video_file->error != VFERROR_NONE) goto failed;
            }
        }
    }

    // Make sure we have at least one stream that we're interested in.
    if (video_file->streams_count == 0) {
        video_file->error = VFERROR_NO_USABLE_STREAMS;
        goto failed;
    }

    // Allocate memory for the video stream packets.
    video_file->packet = av_packet_alloc();

    // Return the pointer of the VIDEOFILE data structure to the calling method.
    return video_file;

    failed:
        FreeVideoFile(video_file, false);
        return video_file;
}

void FreeVideoFile(VIDEOFILE * video_file, bool free_all)
{
    if (!video_file) return;
    
    if (video_file->streams) {
        for (size_t i = 0; i < video_file->streams_count; i++) {
            _VideoFileFreeStream(video_file->streams[i]);
            video_file->streams[i] = NULL;
        }
        free(video_file->streams);
        video_file->streams = NULL;
        video_file->streams_count = 0;
    }

    if (video_file->packet) {
        av_packet_free(video_file->packet);
        video_file->packet = NULL;
    }

    if (video_file->format_context) {
        avformat_close_input(video_file->format_context);
        video_file->format_context = NULL;
    }
    
    if (free_all) {
        video_file->error = VFERROR_NONE;
        free(video_file);
    }
}

void _VideoFileAddStream(VIDEOFILE * video_file, int stream_index)
{
    if (!video_file || stream_index < 0) return;
    VIDEOFILESTREAM * video_stream = (VIDEOFILESTREAM *) calloc(1,sizeof(VIDEOFILESTREAM));
    if (!video_stream) {
        video_file->error = VFERROR_NO_MEMORY;
        return;
    }
    switch (video_file->format_context->streams[stream_index]->codecpar->codec_type) {
        case AVMEDIA_TYPE_AUDIO : video_stream->type = VFSTREAMTYPE_AUDIO; break;
        case AVMEDIA_TYPE_SUBTITLE : video_stream->type = VFSTREAMTYPE_SUBTITLES; break;
        case AVMEDIA_TYPE_VIDEO : video_stream->type = VFSTREAMTYPE_VIDEO; break;
    }
    video_stream->index = stream_index;
    video_stream->isOpen = false;
    video_stream->parent = video_file;
    video_stream->frame = NULL;
    video_stream->FrameHandler = NULL;

    video_file->streams[video_file->streams_count++] = video_stream;
    if (video_file->streams_count % 8 == 0) {
        int rsoi = 0;
        while (stream_index < video_file->format_context->nb_streams) {
            switch (video_file->format_context->streams[stream_index]->codecpar->codec_type) {
                case AVMEDIA_TYPE_AUDIO:
                case AVMEDIA_TYPE_SUBTITLE:
                case AVMEDIA_TYPE_VIDEO: rsoi++; break;
            }
        }
        if (rsoi == 0) return;

        video_file->streams = 
        (VIDEOFILESTREAM **) realloc(video_file->streams,
            sizeof(VIDEOFILESTREAM *) * (video_file->streams_count + 8));
        if (!video_file->streams) {
            video_file->error = VFERROR_NO_MEMORY;
        }
    }
}

void _VideoFileOpenStream(VIDEOFILESTREAM * video_file_stream)
{
    if (!video_file_stream || !video_file_stream->parent || video_file_stream->isOpen) return;

    AVFormatContext * format_context = video_file_stream->parent->format_context;

    // Find the decoder for the video stream.
    video_file_stream->codec = 
        avcodec_find_decoder(format_context->streams[video_file_stream->index]->codecpar->codec_id);
    if (!video_file_stream->codec) {
        video_file_stream->parent->error = VFERROR_NO_DECODER;
        return;
    }

    // Allocate the codec context.
    video_file_stream->codec_context = avcodec_alloc_context3(video_file_stream->codec);
    if (!video_file_stream->codec_context) {
        video_file_stream->parent->error = VFERROR_NO_CODEC_CONTEXT;
        return;
    }

    // Copy the codec paramters from the video stream.
    avcodec_parameters_to_context(
        video_file_stream->codec_context, 
        format_context->streams[video_file_stream->index]->codecpar
    );

    // Open codec
    if (avcodec_open2(video_file_stream->codec_context, video_file_stream->codec, NULL) < 0) {
        video_file_stream->parent->error = VFERROR_NO_CODEC;
        return;
    }

    // Reserve memory for the a frame in the stream.
    video_file_stream->frame = av_frame_alloc();

    video_file_stream->isOpen = true;
}

void _VideoFileFreeStream(VIDEOFILESTREAM * video_file_stream)
{
    if (!video_file_stream || !video_file_stream->parent) return;
    if (video_file_stream->frame) {
        av_frame_free(video_file_stream->frame);
        video_file_stream->frame = NULL;
    }
    
    if (video_file_stream->codec_context) {
        avcodec_free_context(video_file_stream->codec_context);
        video_file_stream->codec_context = NULL;
    }
    video_file_stream->index = -1;
    video_file_stream->isOpen = false;
    video_file_stream->type = VFSTREAMTYPE_UNKNOWN;
    video_file_stream->parent = NULL;
    free(video_file_stream);
}

bool VideoFileReadPacket(VIDEOFILE * video_file)
{
    if (!video_file || video_file->streams == NULL || video_file->streams_count <= 0) return false;
    if (av_read_frame(video_file->format_context, video_file->packet) >= 0) {
        // Find the correct stream for the packet.
        for (size_t i = 0; i < video_file->streams_count; i++) {
            if (!video_file->streams[i]) continue;
            if (video_file->packet->stream_index == video_file->streams[i]->index) {
                if (video_file->streams[i]->FrameHandler) {
                    if (avcodec_send_packet(video_file->streams[i]->codec_context, video_file->streams[i]->frame) == 0) {
                        while (avcod_received_frame(video_file->streams[i]->codec_context, video_file->streams[i]->frame) == 0) {
                            video_file->streams[i]->FrameHandler(video_file->streams[i]);
                        }                   
                    }
                }
            }
        }
        // We return true here, regardless of whether there is a FrameHandler function 
        // for the stream or not.
        return true;     
    } else {
        // No more packets to read from the video file.
        return false;
    }
}

void AddVideoFileStreamFrameHandler(VIDEOFILESTREAM * video_file_stream, bool (*vsf)(VIDEOFILESTREAM *))
{
    if (!video_file_stream) return;
    video_file_stream->FrameHandler = vsf;
}

bool ExampleVideoFrameHandler(VIDEOFILESTREAM * vfs)
{
    return true;
}

int main(int argc, char ** argv)
{
    if (argc < 2) {
        printf("Usage: %s <input video>", argv[0]);
        return 0;
    }

    VIDEOFILE * vf = OpenVideoFile(argv[1]);

    // Get the first video stream.
    size_t i = 0;
    while (i < vf->streams_count && vf->streams[i]->type != VFSTREAMTYPE_VIDEO) i++;

    // Add a handler for the video frame.
    vf->streams[i]->FrameHandler = ExampleVideoFrameHandler;

    // Process the video frames in that stream.
    while (VideoFileReadPacket(vf));
    
    // Free any resources related to the video file.
    FreeVideoFile(vf, true);
}