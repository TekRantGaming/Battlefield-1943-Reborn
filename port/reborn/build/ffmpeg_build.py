"""FFmpeg's sound decoders as a library of their own beside the program: bf1943_ffmpeg.dll, on Linux
libbf1943_ffmpeg.so (part of reborn_build.py).

FFmpeg is under the GNU LGPL 2.1 or later. A program under other terms may use it when the library is a file of its own, so
that a player can put another build of it in its place (section 6b), and when its licence and its sources go with it. So
nothing of FFmpeg is linked into the program: app_build.py's check of the linked program looks for it.

The sources are FFmpeg 4.4 with Xenia's decoder of the Xbox 360's sound (xmaframes), in port/third_party, and
Reborn's src/vorbis_dsp.c. SOURCES are the files that the four decoders in use need:
- xmaframes: the game's sounds (port/platform/audio/sounds)
- xma2: the game's menu music, which Reborn decodes at the first start (game_music.cpp)
- mp3float: Reborn's own music, the narrator and the event's sounds
- vorbis: the weather's sounds (weather_audio.cpp)
The C code alone is built, no assembler code, with the options of the SDK's own build.

EXPORTS and TABLES are everything the program takes. Another build of FFmpeg 4.4 can take the library's place when it has
these names. The tables are two decoders that Reborn's code names instead of asking for them by their number.

VERIFIED on 23 December 2026 against the static libraries of the SDK's build, which the program had inside until then: the
same samples, bit for bit, from Reborn's and WeatherSphere's 118 MP3 and Ogg files, from 511 of the game's streamed sounds
through xma2, and from 120,000 random passes over the game's packets through xmaframes.
"""
import os

import runtime_build
from library_build import WINDOWS, compile_all, link, version_resource

NAME = 'bf1943_ffmpeg.dll' if WINDOWS else 'libbf1943_ffmpeg.so'
EXPORTS = [
    'av_buffer_alloc', 'av_frame_alloc', 'av_frame_free', 'av_log_set_callback', 'av_log_set_level', 'av_mallocz',
    'av_new_packet', 'av_packet_alloc', 'av_packet_free', 'av_packet_unref', 'av_parser_close', 'av_parser_init',
    'av_parser_parse2', 'av_strerror', 'avcodec_alloc_context3', 'avcodec_find_decoder', 'avcodec_flush_buffers',
    'avcodec_free_context', 'avcodec_is_open', 'avcodec_open2', 'avcodec_receive_frame', 'avcodec_send_packet']
TABLES = {'ff_vorbis_decoder': 'weather_audio.cpp', 'ff_xma2_decoder': 'game_music.cpp'}  # and the file that names it
SOURCES = {
    'libavcodec': '''allcodecs avcodec avpacket bitstream bitstream_filters bsf codec_desc codec_par dct dct32_fixed
        dct32_float decode encode fft_float mathtables mdct_float mpegaudio mpegaudio_parser mpegaudiodata
        mpegaudiodec_common mpegaudiodec_float mpegaudiodecheader mpegaudiodsp mpegaudiodsp_data mpegaudiodsp_fixed
        mpegaudiodsp_float null_bsf options parser parsers profiles pthread pthread_frame pthread_slice rdft sinewin
        utils vorbis vorbis_data vorbisdec wma wma_common wma_freqs wmaprodec xiph x86/dct_init x86/mpegaudiodsp''',
    'libavutil': '''avstring bprint buffer channel_layout cpu crc dict error eval fifo float_dsp frame hwcontext imgutils
        log mathematics mem opt parseutils pixdesc random_seed rational reverse samplefmt sha slicethread time utils
        x86/cpu x86/imgutils_init''' + ('' if WINDOWS else ' file_open'),  # random_seed reads /dev/urandom with it
}
# The three lists that FFmpeg's configure writes: what a build of it has.
LISTS = {
    'codec_list.c': 'static const AVCodec *const codec_list[] = {&ff_mp3float_decoder, &ff_vorbis_decoder, '
                    '&ff_xma2_decoder,\n                                            &ff_xmaframes_decoder, NULL};\n',
    'parser_list.c': 'static const AVCodecParser *const parser_list[] = {&ff_mpegaudio_parser, NULL};\n',
    'bsf_list.c': 'static const AVBitStreamFilter *const bitstream_filters[] = {&ff_null_bsf, NULL};\n',
}


def switches(source):
    """The defines of a file of the program that names one of TABLES. Windows gives a table of a DLL only through the
    import table, and Reborn's code does not say that it is in one."""
    names = [name for name, user in sorted(TABLES.items()) if user == os.path.basename(source)]
    return ['-D%s=(*__imp_%s)' % (name, name) for name in names] if WINDOWS else []


def library(ffmpeg, vorbis_dsp, folder):
    """The library, built in folder under NAME when something of it changed. Returns what the program's link takes."""
    for name, text in LISTS.items():
        head = '/* Part of FFmpeg, GNU LGPL 2.1 or later. Written for Battlefield 1943 Reborn on 23 December 2026, in ' \
               'place of the\n   file that FFmpeg\'s configure writes. */\n'
        runtime_build.write_changed(os.path.join(folder, 'libavcodec', name), head + text)
    sources = {vorbis_dsp: 'reborn_vorbis_dsp'}
    for part, names in SOURCES.items():
        for name in names.split():
            sources[os.path.join(ffmpeg, part, *(name + '.c').split('/'))] = '%s_%s' % (part, name.replace('/', '_'))
    parts = compile_all(sources, ['-DHAVE_AV_CONFIG_H', '-D_USE_MATH_DEFINES', '-I' + folder, '-I' + ffmpeg,
                                  # its messages name their source file, and not the folders of who built it
                                  '-fmacro-prefix-map=%s=FFmpeg' % ffmpeg,
                                  '-I' + os.path.join(ffmpeg, 'libavcodec'),
                                  '-I' + os.path.join(ffmpeg, 'compat', 'atomics', 'win32' if WINDOWS else 'gcc')], folder)
    names = os.path.join(folder, 'exports.def' if WINDOWS else 'exports.map')
    if WINDOWS:
        text = 'LIBRARY "%s"\nEXPORTS\n' % NAME + ''.join('  %s\n' % name for name in EXPORTS)
        text += ''.join('  %s DATA\n' % name for name in sorted(TABLES))
        about = version_resource(folder, (4, 4), {
            'CompanyName': 'The FFmpeg developers', 'FileVersion': '4.4', 'InternalName': 'ffmpeg', 'OriginalFilename': NAME,
            'FileDescription': 'FFmpeg 4.4, the sound decoders that Battlefield 1943 Reborn uses', 'ProductName': 'FFmpeg',
            'LegalCopyright': 'Copyright (C) 2000 to 2021 the FFmpeg developers. GNU LGPL 2.1 or later',
            'ProductVersion': '4.4'})
        options = [about, '-lbcrypt', '-Xlinker', '/def:' + names]
    else:
        text = '{\n  global:\n%s  local: *;\n};\n' % ''.join('    %s;\n' % n for n in EXPORTS + sorted(TABLES))
        options = ['-lm', '-pthread', '-Wl,--version-script=' + names]
    runtime_build.write_changed(names, text)
    return link(NAME, parts, folder, options, [names])
