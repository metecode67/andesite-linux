"""Exercise the libsndfile 1.2.2 CAF and AIFF malformed-input backports.

CVE-2026-159355: a CAF desc chunk with channels_per_frame=0 was accepted, so
opening it SFM_RDWR divided by zero while rewriting the header.
CVE-2026-159356: a later COMM chunk that changes the channel count discards
peak_info but leaves the PEAK chunk registered, so aiff_rewrite_header()
dereferenced NULL or resized the PEAK chunk in place.

The fixtures carry the libsndfile 1.2.2 code around both hunks.  This test
applies the package patches with zero fuzz, compiles them with the malformed
CAF/AIFF byte sequences from the upstream regression tests, and checks that the
patched code rejects them while the unpatched code still misbehaves.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/libsndfile"
PATCHES = (
    (PACKAGE / "aiff-peak-null.patch", "CVE-2026-159356",
     {"src/aiff.c", "src/common.h", "src/sndfile.c"}),
    (PACKAGE / "caf-zero-channels.patch", "CVE-2026-159355", {"src/caf.c"}),
)
PEAK_ERROR = "Error in AIFF file, RDWR not possible with inconsistent PEAK chunk."
CAF_ZERO_CHANNELS = bytes.fromhex(
    "63616666000100006465736300000000"
    "0000002040e58880000000006c70636d"
    "00000000000000000000000100000000"
    "00000010646174610000000000000008"
    "0000000000000000"
)
AIFF_PEAK_DISCARDED = bytes.fromhex(
    "464f524d0000006a41494646434f4d4d"
    "00000012000200000001001040088000"
    "0000000000005045414b000000180000"
    "00010000000000000000000000000000"
    "000000000000434f4d4d000000120001"
    "00000001001040088000000000000000"
    "53534e440000000a0000000000000000"
    "0000"
)
AIFF_PEAK_REREAD = bytes.fromhex(
    "464f524d0000008241494646434f4d4d"
    "00000012000200000001001040088000"
    "0000000000005045414b000000180000"
    "00010000000000000000000000000000"
    "000000000000434f4d4d000000120001"
    "00000001001040088000000000000000"
    "5045414b000000100000000100000000"
    "000000000000000053534e440000000a"
    "00000000000000000000"
)
AIFF_PEAK_DISCARDED_SIZE_MATCH = bytes.fromhex(
    "464f524d0000009c41494646434f4d4d"
    "00000012000100000001001040088000"
    "0000000000005045414b000000100000"
    "0001000000000000000000000000434f"
    "4d4d0000001200020000000100104008"
    "80000000000000005045414b00000018"
    "00000001000000000000000000000000"
    "0000000000000000434f4d4d00000012"
    "00010000000100104008800000000000"
    "000053534e440000000a000000000000"
    "00000000"
)


def make_valid_caf():
    data = bytearray(CAF_ZERO_CHANNELS)
    data[36:40] = (2).to_bytes(4, "big")  # bytes per packet
    data[44:48] = (1).to_bytes(4, "big")  # channels per frame
    return bytes(data)


def make_valid_aiff():
    comm = (b"COMM" + (18).to_bytes(4, "big") + (1).to_bytes(2, "big")
            + (1).to_bytes(4, "big") + (16).to_bytes(2, "big")
            + bytes.fromhex("40088000000000000000"))
    peak = b"PEAK" + (16).to_bytes(4, "big") + (1).to_bytes(4, "big") + bytes(12)
    ssnd = b"SSND" + (10).to_bytes(4, "big") + bytes(10)
    body = b"AIFF" + comm + peak + ssnd
    return b"FORM" + len(body).to_bytes(4, "big") + body


FIXTURE_SRC_COMMON_H = r"""#ifndef FIXTURE_COMMON_H
#define FIXTURE_COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAKE_MARKER(a, b, c, d) ((((uint32_t) (a)) << 24) | ((uint32_t) (b) << 16) | ((uint32_t) (c) << 8) | (uint32_t) (d))

#define SF_ERR_NO_ERROR 0
#define SF_ERR_UNRECOGNISED_FORMAT 1
#define SF_ERR_SYSTEM 2
#define SF_ERR_MALFORMED_FILE 3
#define SF_ERR_UNSUPPORTED_ENCODING 4
#define SF_MAX_CHANNELS 1024

#define SFM_READ 0x10
#define SFM_WRITE 0x20
#define SFM_RDWR 0x30

#define BHW1(x) ((uint8_t) (x))
#define BHW2(x) ((uint16_t) (x))
#define BHW3(x) ((uint32_t) (x))
#define BHW4(x) ((uint32_t) (x))
#define BHW8(x) ((uint64_t) (x))
#define BHWm(x) ((uint32_t) (x))
#define BHWf(x) ((double) (x))
#define BHWv(x) ((const void *) (x))
#define BHWz(x) ((size_t) (x))

typedef int64_t sf_count_t;

typedef struct
{
    int samplerate;
    int channels;
    int format;
    sf_count_t frames;
} SF_INFO;

typedef struct
{
    const unsigned char *data;
    size_t len;
    size_t pos;
    int mode;
} PSF_FILE;

typedef struct
{
    double value;
    sf_count_t position;
} PEAK_POS;

typedef struct
{
    int peak_loc;
    unsigned int version;
    unsigned int timestamp;
    PEAK_POS peaks [1];
} PEAK_INFO;

static inline PEAK_INFO *
peak_info_calloc (int channels)
{
    return calloc (1, sizeof (PEAK_INFO) + (size_t) channels * sizeof (PEAK_POS));
}

typedef struct
{
    uint64_t hash;
    uint32_t mark32;
    sf_count_t offset;
    uint32_t len;
} READ_CHUNK;

#define FIXTURE_MAX_CHUNKS 32
typedef struct
{
    uint32_t count;
    uint32_t used;
    READ_CHUNK chunks [FIXTURE_MAX_CHUNKS];
} READ_CHUNKS;

typedef struct
{
    unsigned char *ptr;
    sf_count_t len;
    sf_count_t indx;
} SF_HEADER;

typedef struct
{
    sf_count_t comm_offset;
    sf_count_t ssnd_offset;
} AIFF_PRIVATE;

typedef struct sf_private_tag
{
    PSF_FILE file;
    SF_INFO sf;
    PEAK_INFO *peak_info;
    READ_CHUNKS rchunks;
    SF_HEADER header;
    void *container_data;
    sf_count_t filelength;
    sf_count_t datalength;
    sf_count_t dataoffset;
    sf_count_t dataend;
    int bytewidth;
} SF_PRIVATE;

enum
{
	SFE_NO_ERROR = SF_ERR_NO_ERROR,
	SFE_MALFORMED_FILE = SF_ERR_MALFORMED_FILE,
	SFE_INTERNAL,
	SFE_BAD_OPEN_FORMAT,
	SFE_UNIMPLEMENTED,
	SFE_MALLOC_FAILED,
	SFE_CAF_NOT_CAF,
	SFE_CAF_NO_DESC,
	SFE_CAF_BAD_PEAK,
	SFE_CHANNEL_COUNT_ZERO,
	SFE_AIFF_NO_FORM,
	SFE_AIFF_AIFF_NO_FORM,
	SFE_AIFF_COMM_NO_FORM,
	SFE_AIFF_SSND_NO_COMM,
	SFE_AIFF_UNKNOWN_CHUNK,
	SFE_AIFF_COMM_CHUNK_SIZE,
	SFE_AIFF_BAD_COMM_CHUNK,
	SFE_AIFF_PEAK_B4_COMM,
	SFE_AIFF_BAD_PEAK,
	SFE_AIFF_NO_SSND,
	SFE_AIFF_NO_DATA,
	SFE_AIFF_RW_SSND_NOT_LAST,

	SFE_AU_UNKNOWN_FORMAT,
	SFE_AU_NO_DOTSND,
	SFE_AU_EMBED_BAD_LEN,

	SFE_WAV_BAD_PEAK};

void psf_log_printf (SF_PRIVATE *psf, const char *format, ...);
int psf_binheader_writef (SF_PRIVATE *psf, const char *format, ...);
int psf_find_read_chunk_m32 (const READ_CHUNKS *pchk, uint32_t marker);
sf_count_t psf_fseek (SF_PRIVATE *psf, sf_count_t offset, int whence);
size_t psf_fread (void *ptr, size_t size, size_t items, SF_PRIVATE *psf);
size_t psf_fwrite (const void *ptr, size_t size, size_t items, SF_PRIVATE *psf);
const char *fixture_error_string (int errnum);
int fixture_caf_open (SF_PRIVATE *psf, int mode);
int fixture_aiff_open (SF_PRIVATE *psf, int *stage);

#endif
"""

FIXTURE_SRC_CAF_C = r"""#include "common.h"

#define caff_MARKER MAKE_MARKER ('c', 'a', 'f', 'f')
#define desc_MARKER MAKE_MARKER ('d', 'e', 's', 'c')
#define data_MARKER MAKE_MARKER ('d', 'a', 't', 'a')
#define lpcm_MARKER MAKE_MARKER ('l', 'p', 'c', 'm')
#define SF_FORMAT_CAF 0x180000
#define SF_FORMAT_PCM_16 0x0002

typedef struct
{
    uint32_t fmt_id;
    uint32_t fmt_flags;
    uint32_t pkt_bytes;
    uint32_t frames_per_packet;
    uint32_t channels_per_frame;
    uint32_t bits_per_chan;
} DESC_CHUNK;

static uint32_t
read_be32 (const unsigned char *p)
{
    return ((uint32_t) p [0] << 24) | ((uint32_t) p [1] << 16) | ((uint32_t) p [2] << 8) | p [3] ;
}

static int
caf_read_header (SF_PRIVATE *psf)
{   DESC_CHUNK desc ;
    const unsigned char *data = psf->file.data ;
    size_t len = psf->file.len ;
    sf_count_t chunk_size = 32 ;
    size_t marker_pos = 0 ;
    uint32_t data_size ;
    size_t i ;

    if (len < 52 || memcmp (data, "caff", 4) != 0)
        return SFE_CAF_NOT_CAF ;
    if (memcmp (data + 8, "desc", 4) != 0)
        return SFE_CAF_NO_DESC ;

    desc.fmt_id = read_be32 (data + 28) ;
    desc.fmt_flags = read_be32 (data + 32) ;
    desc.pkt_bytes = read_be32 (data + 36) ;
    desc.frames_per_packet = read_be32 (data + 40) ;
    desc.channels_per_frame = read_be32 (data + 44) ;
    desc.bits_per_chan = read_be32 (data + 48) ;

	psf_log_printf (psf, "  Format id    : %M\n  Format flags : %x\n  Bytes / packet   : %u\n"
			"  Frames / packet  : %u\n  Channels / frame : %u\n  Bits / channel   : %u\n",
			desc.fmt_id, desc.fmt_flags, desc.pkt_bytes, desc.frames_per_packet, desc.channels_per_frame, desc.bits_per_chan) ;

	if (desc.channels_per_frame > SF_MAX_CHANNELS)
	{	psf_log_printf (psf, "**** Bad channels per frame value %u.\n", desc.channels_per_frame) ;
		return SFE_MALFORMED_FILE ;
		} ;

    psf->sf.channels = desc.channels_per_frame ;
    if (desc.fmt_id != lpcm_MARKER)
        return SFE_UNIMPLEMENTED ;
    if (desc.fmt_flags & 1)
    {   if (desc.bits_per_chan == 32 && desc.pkt_bytes == 4 * desc.channels_per_frame)
            psf->bytewidth = 4 ;
        else if (desc.bits_per_chan == 64 && desc.pkt_bytes == 8 * desc.channels_per_frame)
            psf->bytewidth = 8 ;
        else
            return SFE_UNIMPLEMENTED ;
        }
    else
    {   if (desc.bits_per_chan == 16 && desc.pkt_bytes == 2 * desc.channels_per_frame)
            psf->bytewidth = 2 ;
        else
            return SFE_UNIMPLEMENTED ;
        }

    for (i = 52 ; i + 12 <= len ; i++)
        if (memcmp (data + i, "data", 4) == 0)
        {   marker_pos = i ;
            break ;
            }
    if (marker_pos == 0)
        return SFE_MALFORMED_FILE ;
    data_size = read_be32 (data + marker_pos + 8) ;
    psf->datalength = (sf_count_t) data_size - 4 ;
    psf->dataoffset = (sf_count_t) marker_pos + 16 ;
    psf->sf.format = SF_FORMAT_CAF | SF_FORMAT_PCM_16 ;
    if (psf->datalength < 0 || psf->dataoffset + psf->datalength > (sf_count_t) len)
        return SFE_MALFORMED_FILE ;
    if (psf->bytewidth > 0)
        psf->sf.frames = psf->datalength / psf->bytewidth ;
    (void) chunk_size ;
    return 0 ;
}

static int
caf_write_header (SF_PRIVATE *psf, int calc_length)
{
    if (calc_length)
    {   psf->filelength = (sf_count_t) psf->file.len ;
        psf->datalength = psf->filelength - psf->dataoffset ;
        if (psf->dataend)
            psf->datalength -= psf->filelength - psf->dataend ;
        if (psf->bytewidth > 0)
            psf->sf.frames = psf->datalength / (psf->bytewidth * psf->sf.channels) ;
        }
    return 0 ;
}

int
fixture_caf_open (SF_PRIVATE *psf, int mode)
{   int error = 0 ;

    psf->file.mode = mode ;
    psf->filelength = (sf_count_t) psf->file.len ;
    if (mode == SFM_READ || (mode == SFM_RDWR && psf->filelength > 0))
    {   if ((error = caf_read_header (psf)))
            return error ;
        }
    if (mode == SFM_WRITE || mode == SFM_RDWR)
    {   if ((error = caf_write_header (psf, 0)))
            return error ;
        }
    /* validate_sfinfo() rejects zero channels; the error path closes the file,
    ** which rewrites the header with calc_length set.
    */
    if (mode == SFM_RDWR && psf->sf.channels == 0)
    {   error = SFE_CHANNEL_COUNT_ZERO ;
        caf_write_header (psf, 1) ;
        return error ;
        }
    if (mode == SFM_RDWR)
        error = caf_write_header (psf, 1) ;
    return error ;
}
"""

FIXTURE_SRC_AIFF_C = r"""#include "common.h"

#include <time.h>

#define SIZEOF_SSND_CHUNK 8
#define AIFF_PEAK_CHUNK_SIZE(ch) (2 * sizeof (int) + (ch) * (sizeof (float) + sizeof (int)))

#define FORM_MARKER (MAKE_MARKER ('F', 'O', 'R', 'M'))
#define COMM_MARKER (MAKE_MARKER ('C', 'O', 'M', 'M'))
#define SSND_MARKER (MAKE_MARKER ('S', 'S', 'N', 'D'))
#define PEAK_MARKER (MAKE_MARKER ('P', 'E', 'A', 'K'))

static uint16_t
read_be16 (const unsigned char *p)
{
    return (uint16_t) (((uint16_t) p [0] << 8) | p [1]) ;
}

static uint32_t
read_be32 (const unsigned char *p)
{
    return ((uint32_t) p [0] << 24) | ((uint32_t) p [1] << 16) | ((uint32_t) p [2] << 8) | p [3] ;
}

static int
aiff_rewrite_header (SF_PRIVATE *psf)
{	AIFF_PRIVATE *paiff = psf->container_data ;

	/* Assuming here that the header has already been written and just
	** needs to be corrected for new data length. That means that we
	** only change the length fields of the FORM and SSND chunks ;
	** everything else can be skipped over.
	*/
	int k, ch, comm_size, comm_frames ;
	sf_count_t header_len ;

	/* Calculate the header length rather than use dataoffset, as AIFF files
	** can have additional padding offset bytes which aren't usefully a part of
	** the header.
	*/
	header_len = paiff->ssnd_offset + 8 + SIZEOF_SSND_CHUNK ;
	if (psf->header.len < header_len || header_len > psf->dataoffset)
		return SFE_INTERNAL ;
	psf_fseek (psf, 0, SEEK_SET) ;
	psf_fread (psf->header.ptr, header_len, 1, psf) ;

	psf->header.indx = 0 ;

	/* FORM chunk. */
	psf_binheader_writef (psf, "Etm8", BHWm (FORM_MARKER), BHW8 (psf->filelength - 8)) ;

	/* COMM chunk. */
	if ((k = psf_find_read_chunk_m32 (&psf->rchunks, COMM_MARKER)) >= 0)
	{	psf->header.indx = psf->rchunks.chunks [k].offset - 8 ;
		comm_frames = psf->sf.frames ;
		comm_size = psf->rchunks.chunks [k].len ;
		psf_binheader_writef (psf, "Em42t4", BHWm (COMM_MARKER), BHW4 (comm_size), BHW2 (psf->sf.channels), BHW4 (comm_frames)) ;
		} ;

	/* PEAK chunk. */
	if ((k = psf_find_read_chunk_m32 (&psf->rchunks, PEAK_MARKER)) >= 0)
	{	psf->header.indx = psf->rchunks.chunks [k].offset - 8 ;
		psf_binheader_writef (psf, "Em4", BHWm (PEAK_MARKER), BHW4 (AIFF_PEAK_CHUNK_SIZE (psf->sf.channels))) ;
		psf_binheader_writef (psf, "E44", BHW4 (1), BHW4 (time (NULL))) ;
		for (ch = 0 ; ch < psf->sf.channels ; ch++)
			psf_binheader_writef (psf, "Eft8", BHWf ((float) psf->peak_info->peaks [ch].value), BHW8 (psf->peak_info->peaks [ch].position)) ;
		} ;


	/* SSND chunk. */
	if ((k = psf_find_read_chunk_m32 (&psf->rchunks, SSND_MARKER)) >= 0)
	{	psf->header.indx = psf->rchunks.chunks [k].offset - 8 ;
		psf_binheader_writef (psf, "Etm8", BHWm (SSND_MARKER), BHW8 (psf->datalength + SIZEOF_SSND_CHUNK)) ;
		} ;

	/* Header mangling complete so write it out. */
	psf_fseek (psf, 0, SEEK_SET) ;
	psf_fwrite (psf->header.ptr, psf->header.indx, 1, psf) ;

	return 0 ;
} /* aiff_rewrite_header */

static int
aiff_read_header (SF_PRIVATE *psf)
{   const unsigned char *data = psf->file.data ;
    size_t len = psf->file.len ;
    AIFF_PRIVATE *paiff = calloc (1, sizeof (AIFF_PRIVATE)) ;
    uint32_t form_size ;
    size_t pos ;
    int have_ssnd = 0 ;

    if (paiff == NULL)
        return SFE_MALLOC_FAILED ;
    psf->container_data = paiff ;
    psf->filelength = (sf_count_t) len ;

    if (len < 12 || memcmp (data, "FORM", 4) != 0)
        return SFE_AIFF_NO_FORM ;
    form_size = read_be32 (data + 4) ;
    if (memcmp (data + 8, "AIFF", 4) != 0 && memcmp (data + 8, "AIFC", 4) != 0)
        return SFE_AIFF_NO_FORM ;
    if (form_size + 8 > len)
        form_size = (uint32_t) (len - 8) ;

    if (psf->rchunks.used >= FIXTURE_MAX_CHUNKS)
        return SFE_INTERNAL ;
    {
        READ_CHUNK *chunk = &psf->rchunks.chunks [psf->rchunks.used++] ;
        chunk->mark32 = FORM_MARKER ;
        chunk->offset = 8 ;
        chunk->len = form_size ;
    }

    pos = 12 ;
    while (pos + 8 <= len)
    {   uint32_t marker = read_be32 (data + pos) ;
        uint32_t chunk_size = read_be32 (data + pos + 4) ;
        size_t payload = pos + 8 ;

        if (payload + chunk_size > len)
            return SFE_MALFORMED_FILE ;
        if (psf->rchunks.used >= FIXTURE_MAX_CHUNKS)
            return SFE_INTERNAL ;
        {
            READ_CHUNK *chunk = &psf->rchunks.chunks [psf->rchunks.used++] ;
            chunk->mark32 = marker ;
            chunk->offset = (sf_count_t) payload ;
            chunk->len = chunk_size ;
        }
        switch (marker)
        {   case COMM_MARKER :
            {
                int channels = read_be16 (data + payload) ;
                uint16_t sample_size = read_be16 (data + payload + 6) ;
                if (channels < 1 || channels > SF_MAX_CHANNELS)
                    return SFE_AIFF_BAD_COMM_CHUNK ;
                if (psf->sf.channels != channels && psf->peak_info)
                {   free (psf->peak_info) ;
                    psf->peak_info = NULL ;
                    }
                psf->sf.channels = channels ;
                psf->sf.frames = (sf_count_t) read_be32 (data + payload + 2) ;
                psf->bytewidth = sample_size / 8 ;
                psf->sf.format = 0x020000 | 0x0002 ;
                break ;
            }
            case PEAK_MARKER :
            {
                int ch ;
                if (chunk_size != AIFF_PEAK_CHUNK_SIZE (psf->sf.channels))
                    return SFE_WAV_BAD_PEAK ;
                free (psf->peak_info) ;
                psf->peak_info = peak_info_calloc (psf->sf.channels) ;
                if (psf->peak_info == NULL)
                    return SFE_MALLOC_FAILED ;
                psf->peak_info->version = read_be32 (data + payload) ;
                psf->peak_info->timestamp = read_be32 (data + payload + 4) ;
                for (ch = 0 ; ch < psf->sf.channels ; ch++)
                {   uint32_t value = read_be32 (data + payload + 8 + (size_t) ch * 8) ;
                    memcpy (&psf->peak_info->peaks [ch].value, &value, sizeof (value)) ;
                    psf->peak_info->peaks [ch].position = (sf_count_t) read_be32 (data + payload + 12 + (size_t) ch * 8) ;
                    }
                psf->peak_info->peak_loc = 1 ;
                break ;
            }
            case SSND_MARKER :
                paiff->ssnd_offset = (sf_count_t) pos ;
                psf->datalength = (sf_count_t) chunk_size - 8 ;
                psf->dataoffset = (sf_count_t) payload + 8 ;
                if (psf->datalength < 0 || psf->dataoffset + psf->datalength > psf->filelength)
                    return SFE_AIFF_NO_DATA ;
                have_ssnd = 1 ;
                break ;
            default :
                break ;
            }
        pos = payload + chunk_size ;
        if (chunk_size & 1)
            pos++ ;
        }
    if (! have_ssnd)
        return SFE_AIFF_NO_SSND ;
    return 0 ;
}

int
fixture_aiff_open (SF_PRIVATE *psf, int *stage)
{   int error ;

    *stage = 0 ;
    psf->file.mode = SFM_RDWR ;
    if ((error = aiff_read_header (psf)) != 0)
        return error ;
    psf->header.len = psf->dataoffset + 64 ;
    psf->header.ptr = calloc (1, (size_t) psf->header.len) ;
    if (psf->header.ptr == NULL)
        return SFE_MALLOC_FAILED ;
    *stage = 1 ;
    return aiff_rewrite_header (psf) ;
}
"""

FIXTURE_SRC_SNDFILE_C = r"""#include "common.h"

typedef struct
{
    int error;
    const char *str;
} ErrorStruct;

ErrorStruct SndfileErrors [] =
{
    { SFE_MALFORMED_FILE, "Supported file format but file is malformed." },
    { SFE_CHANNEL_COUNT_ZERO, "Error : Channel count is zero." },
    { SFE_AIFF_NO_FORM, "Error in AIFF file, bad 'FORM' marker." },
    { SFE_AIFF_AIFF_NO_FORM, "Error in AIFF file, 'AIFF' marker without 'FORM'." },
    { SFE_AIFF_COMM_NO_FORM, "Error in AIFF file, 'COMM' marker without 'FORM'." },
    { SFE_AIFF_SSND_NO_COMM, "Error in AIFF file, 'SSND' marker without 'COMM'." },
    { SFE_AIFF_UNKNOWN_CHUNK, "Error in AIFF file, unknown chunk." },
    { SFE_AIFF_COMM_CHUNK_SIZE, "Error in AIFF file, bad 'COMM' chunk size." },
    { SFE_AIFF_BAD_COMM_CHUNK, "Error in AIFF file, bad 'COMM' chunk." },
    { SFE_AIFF_PEAK_B4_COMM, "Error in AIFF file. 'PEAK' chunk found before 'COMM' chunk." },
    { SFE_AIFF_BAD_PEAK, "Error in AIFF file. Bad 'PEAK' chunk." },
	{	SFE_AIFF_NO_SSND		, "Error in AIFF file, bad 'SSND' chunk." },
	{	SFE_AIFF_NO_DATA		, "Error in AIFF file, no sound data." },
	{	SFE_AIFF_RW_SSND_NOT_LAST, "Error in AIFF file, RDWR only possible if SSND chunk at end of file." },

	{	SFE_AU_UNKNOWN_FORMAT	, "Error in AU file, unknown format." },
	{	SFE_AU_NO_DOTSND		, "Error in AU file, missing '.snd' or 'dns.' marker." },
    { SFE_AU_EMBED_BAD_LEN, "Embedded AU file with unknown length." },
    { 0, NULL }
};

const char *
fixture_error_string (int errnum)
{
    int k ;
    for (k = 0 ; SndfileErrors [k].str != NULL ; k++)
        if (SndfileErrors [k].error == errnum)
            return SndfileErrors [k].str ;
    return NULL ;
}
"""

FIXTURE_HARNESS_C = r"""#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
psf_log_printf (SF_PRIVATE *psf, const char *format, ...)
{
    (void) psf ;
    (void) format ;
}

sf_count_t
psf_fseek (SF_PRIVATE *psf, sf_count_t offset, int whence)
{
    (void) whence ;
    if (offset >= 0 && (size_t) offset <= psf->file.len)
        psf->file.pos = (size_t) offset ;
    return offset ;
}

size_t
psf_fread (void *ptr, size_t size, size_t items, SF_PRIVATE *psf)
{
    size_t bytes = size * items ;
    if (bytes / size != items || psf->file.pos + bytes > psf->file.len)
        return 0 ;
    memcpy (ptr, psf->file.data + psf->file.pos, bytes) ;
    psf->file.pos += bytes ;
    return items ;
}

size_t
psf_fwrite (const void *ptr, size_t size, size_t items, SF_PRIVATE *psf)
{
    (void) ptr ;
    (void) size ;
    (void) psf ;
    return items ;
}

int
psf_binheader_writef (SF_PRIVATE *psf, const char *format, ...)
{
    size_t bytes = 0 ;
    const char *p ;

    for (p = format ; *p ; p++)
    {   switch (*p)
        {   case '1' : case 'b' : bytes += 1 ; break ;
            case '2' : case 'e' : bytes += 2 ; break ;
            case '3' : case '4' : case 'm' : case 'f' : case 't' : bytes += 4 ; break ;
            case '8' : case 'd' : bytes += 8 ; break ;
            default : break ;
            }
        }
    if (psf->header.indx + (sf_count_t) bytes <= psf->header.len)
        memset (psf->header.ptr + psf->header.indx, 0, bytes) ;
    psf->header.indx += (sf_count_t) bytes ;
    return (int) bytes ;
}

int
psf_find_read_chunk_m32 (const READ_CHUNKS *pchk, uint32_t marker)
{
    uint32_t k ;
    for (k = 0 ; k < pchk->used ; k++)
        if (pchk->chunks [k].mark32 == marker)
            return (int) k ;
    return -1 ;
}

int
main (int argc, char **argv)
{
    unsigned char *data ;
    FILE *file ;
    long size ;
    SF_PRIVATE psf ;
    int ret ;

    if (argc != 3)
        return 2 ;
    file = fopen (argv [2], "rb") ;
    if (file == NULL)
        return 2 ;
    if (fseek (file, 0, SEEK_END) != 0)
        return 2 ;
    size = ftell (file) ;
    if (size < 0)
        return 2 ;
    rewind (file) ;
    data = malloc ((size_t) size + 1) ;
    if (data == NULL)
        return 2 ;
    if (fread (data, 1, (size_t) size, file) != (size_t) size)
        return 2 ;
    fclose (file) ;

    memset (&psf, 0, sizeof (psf)) ;
    psf.file.data = data ;
    psf.file.len = (size_t) size ;

    if (strcmp (argv [1], "caf") == 0)
    {   ret = fixture_caf_open (&psf, SFM_RDWR) ;
        if (ret == 0)
            puts ("opened") ;
        else if (ret == SFE_MALFORMED_FILE)
            puts ("malformed") ;
        else
            printf ("error=%d\n", ret) ;
        }
    else if (strcmp (argv [1], "aiff") == 0)
    {   int stage = 0 ;
        const char *message ;
        ret = fixture_aiff_open (&psf, &stage) ;
        if (stage == 0)
            printf ("parse-error=%d\n", ret) ;
        else if (ret == 0)
            puts ("rewritten") ;
        else
        {   message = fixture_error_string (ret) ;
            printf ("rewrite-error=%s\n", message ? message : "unknown") ;
            }
        }
    else
        return 2 ;

    free (psf.peak_info) ;
    free (psf.container_data) ;
    free (psf.header.ptr) ;
    free (data) ;
    return 0 ;
}
"""

FIXTURE = {
    "src/common.h": FIXTURE_SRC_COMMON_H,
    "src/caf.c": FIXTURE_SRC_CAF_C,
    "src/aiff.c": FIXTURE_SRC_AIFF_C,
    "src/sndfile.c": FIXTURE_SRC_SNDFILE_C,
    "harness.c": FIXTURE_HARNESS_C,
}


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class LibsndfileMalformed(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-libsndfile-malformed.")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.root = Path(cls.tmp.name)
        cls.inputs = cls.root / "inputs"
        cls.inputs.mkdir()
        cls.input_files = {}
        for name, data in {
            "caf_zero": CAF_ZERO_CHANNELS,
            "caf_valid": make_valid_caf(),
            "aiff_discarded": AIFF_PEAK_DISCARDED,
            "aiff_reread": AIFF_PEAK_REREAD,
            "aiff_discarded_size_match": AIFF_PEAK_DISCARDED_SIZE_MATCH,
            "aiff_valid": make_valid_aiff(),
        }.items():
            path = cls.inputs / name
            path.write_bytes(data)
            cls.input_files[name] = path

        cls.unpatched = cls.build_fixture("unpatched", apply_patches=False)
        cls.patched = cls.build_fixture("patched", apply_patches=True)

    @classmethod
    def build_fixture(cls, name, apply_patches):
        directory = cls.root / name
        for rel, text in FIXTURE.items():
            path = directory / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        if apply_patches:
            for patch, _, _ in PATCHES:
                result = subprocess.run(
                    ["patch", "-p1", "-N", "--fuzz=0", "--no-backup-if-mismatch",
                     "-i", str(patch)],
                    cwd=directory, capture_output=True, text=True, timeout=30)
                if result.returncode:
                    raise AssertionError(f"{patch.name} does not apply to the 1.2.2 fixture:\\n"
                                         + result.stdout + result.stderr)
        binary = directory / "harness"
        sources = [str(directory / "src" / fn) for fn in ("caf.c", "aiff.c", "sndfile.c")]
        result = subprocess.run(
            [os.environ.get("CC", "cc"), "-std=c11", "-O0", "-Wall", "-Wextra", "-Werror",
             "-I", str(directory / "src"), *sources, str(directory / "harness.c"),
             "-o", str(binary)],
            capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(f"cannot compile the {name} fixture:\\n" + result.stderr)
        return binary

    def run_fixture(self, binary, kind, input_name):
        result = subprocess.run([str(binary), kind, str(self.input_files[input_name])],
                                capture_output=True, timeout=10)
        return result.returncode, result.stdout.decode("utf-8", "replace")

    def test_recipe_declares_the_backports(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        self.assertIn("version=1.2.2", recipe)
        match = re.search(r"(?m)^release=([0-9]+)$", recipe)
        self.assertIsNotNone(match)
        self.assertGreaterEqual(int(match.group(1)), 2)
        for patch, cve, touched in PATCHES:
            with self.subTest(patch=patch.name):
                self.assertTrue(patch.is_file())
                text = patch.read_text()
                self.assertIn(cve, text)
                paths = {line[6:] for line in text.splitlines()
                         if line.startswith("+++ b/")}
                self.assertEqual(paths, touched)
                self.assertNotIn("diff --git a/tests/", text)

    def test_patched_caf_rejects_zero_channels(self):
        code, output = self.run_fixture(self.patched, "caf", "caf_zero")
        self.assertEqual(code, 0)
        self.assertEqual(output, "malformed\n")
        code, output = self.run_fixture(self.patched, "caf", "caf_valid")
        self.assertEqual(code, 0)
        self.assertEqual(output, "opened\n")

    def test_patched_aiff_rejects_inconsistent_peak(self):
        for input_name in ("aiff_discarded", "aiff_reread", "aiff_discarded_size_match"):
            with self.subTest(input=input_name):
                code, output = self.run_fixture(self.patched, "aiff", input_name)
                self.assertEqual(code, 0)
                self.assertEqual(output, f"rewrite-error={PEAK_ERROR}\n")
        code, output = self.run_fixture(self.patched, "aiff", "aiff_valid")
        self.assertEqual(code, 0)
        self.assertEqual(output, "rewritten\n")

    def test_unpatched_caf_reproduces_divide_by_zero(self):
        code, output = self.run_fixture(self.unpatched, "caf", "caf_zero")
        self.assertNotEqual(code, 0)
        self.assertNotIn("malformed", output)

    def test_unpatched_aiff_reproduces_null_and_size_faults(self):
        for input_name in ("aiff_discarded", "aiff_discarded_size_match"):
            with self.subTest(input=input_name):
                code, output = self.run_fixture(self.unpatched, "aiff", input_name)
                self.assertNotEqual(code, 0)
                self.assertNotIn(PEAK_ERROR, output)
        code, output = self.run_fixture(self.unpatched, "aiff", "aiff_reread")
        self.assertEqual(code, 0)
        self.assertEqual(output, "rewritten\n")


if __name__ == "__main__":
    unittest.main()
