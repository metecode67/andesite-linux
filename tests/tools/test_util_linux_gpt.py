"""Check the util-linux 2.42.4 GPT partition range validation backport.

The recipe patches libblkid's GPT parser with upstream commit 7bb660b6e8cc
(GHSA-j69r-f6qq-4874).  An entry with ending_lba < starting_lba used to wrap
the uint64 partition size to ~18 EiB and pass the usable-area check.  This
test applies the package patch to the unmodified 2.42.4 gpt.c, compiles it
with minimal libblkid stubs, and probes crafted GPT images with the real
parser code.
"""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import uuid
import zlib

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/util-linux"
PATCH = PACKAGE / "0001-libblkid-gpt-extend-partition-validation.patch"
FIXTURE = Path(__file__).with_name("util-linux-2.42.4-gpt.c")
FIXTURE_SHA256 = "1bd8a959fce7ec77b79693b0050725a0f33c4cea1cbe5f22cb53acfe59007a80"
SECTOR = 512
SECTORS = 64
PARTITION_TYPE = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")

PARTITIONS_H = r"""
#ifndef FAKE_PARTITIONS_H
#define FAKE_PARTITIONS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
typedef struct fake_probe *blkid_probe;
typedef struct fake_partlist *blkid_partlist;
typedef struct fake_partition *blkid_partition;
typedef struct fake_parttable *blkid_parttable;
struct blkid_idmag {
    const char *magic;
    unsigned int len;
    unsigned int hint;
    const char *hoff;
    long kboff;
    unsigned int sboff;
    int is_zoned;
    long zonenum;
    long kboff_inzone;
};
struct blkid_idinfo {
    const char *name;
    int usage;
    int flags;
    int minsz;
    int (*probefunc)(blkid_probe, const struct blkid_idmag *);
    struct blkid_idmag magics[];
};
#define BLKID_NONE_MAGIC {{ NULL }}
#define BLKID_PROBE_OK 0
#define BLKID_PROBE_NONE 1
#define BLKID_PARTS_FORCE_GPT 1
#define BLKID_PARTS_ENTRY_DETAILS 2
#define MBR_GPT_PARTITION 0xee
#define LOWPROBE 0
#define DBG(t, x) do { } while (0)
#define le32_to_cpu(x) (x)
#define le64_to_cpu(x) (x)
static inline uint16_t swab16(uint16_t x)
{
    return (uint16_t)((x >> 8) | (x << 8));
}
static inline uint32_t swab32(uint32_t x)
{
    return (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24);
}
struct dos_partition {
    unsigned char pad[4];
    unsigned char sys_ind;
    unsigned char rest[11];
} __attribute__((packed));
uint64_t blkid_probe_get_size(blkid_probe pr);
unsigned int blkid_probe_get_sectorsize(blkid_probe pr);
const unsigned char *blkid_probe_get_buffer(blkid_probe pr, uint64_t off, size_t len);
const unsigned char *blkid_probe_get_sector(blkid_probe pr, uint64_t lba);
int blkid_probe_verify_csum(blkid_probe pr, uint32_t crc, uint32_t expected);
int blkid_partitions_get_flags(blkid_probe pr);
int blkid_partitions_need_typeonly(blkid_probe pr);
int blkid_partitions_set_ptuuid(blkid_probe pr, unsigned char *uuid);
blkid_partlist blkid_probe_get_partlist(blkid_probe pr);
blkid_parttable blkid_partlist_new_parttable(blkid_partlist ls, const char *type,
                                              uint64_t offset);
int blkid_parttable_set_uuid(blkid_parttable tab, const unsigned char *uuid);
int blkid_partlist_increment_partno(blkid_partlist ls);
blkid_partition blkid_partlist_add_partition(blkid_partlist ls, blkid_parttable tab,
                                             uint64_t start, uint64_t size);
int blkid_partition_set_utf8name(blkid_partition par, unsigned char *name, size_t len,
                                 int enc);
int blkid_partition_set_uuid(blkid_partition par, const unsigned char *uuid);
int blkid_partition_set_type_uuid(blkid_partition par, const unsigned char *uuid);
int blkid_partition_set_flags(blkid_partition par, uint64_t flags);
void blkid_probe_use_wiper(blkid_probe pr, uint64_t off, size_t len);
int blkid_probe_set_magic(blkid_probe pr, uint64_t off, size_t len,
                          unsigned char *magic);
int mbr_is_valid_magic(const unsigned char *data);
const struct dos_partition *mbr_get_partition(const unsigned char *data, int i);
#define UL_ENCODE_UTF16LE 1
#endif
"""

CRC32_H = r"""
#ifndef FAKE_CRC32_H
#define FAKE_CRC32_H
#include <stdint.h>
#include <stddef.h>
uint32_t ul_crc32_exclude_offset(uint32_t seed, const unsigned char *buf, size_t len,
                                 size_t exclude_off, size_t exclude_len,
                                 uint8_t exclude_fill);
#endif
"""

HARNESS_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "partitions.h"
#include "crc32.h"

struct fake_partition {
    int partno;
    uint64_t start;
    uint64_t size;
};
struct fake_partlist {
    struct fake_partition parts[16];
    int n;
    int next_partno;
};
struct fake_parttable {
    int dummy;
};
struct fake_probe {
    unsigned char *data;
    size_t size;
    unsigned sectorsize;
    int flags;
    struct fake_partlist ls;
};

static uint32_t crc32_add(uint32_t crc, unsigned char c)
{
    crc ^= c;
    for (int i = 0; i < 8; i++)
        crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    return crc;
}

uint32_t ul_crc32_exclude_offset(uint32_t seed, const unsigned char *buf, size_t len,
                                 size_t exclude_off, size_t exclude_len,
                                 uint8_t exclude_fill)
{
    uint32_t crc = seed;
    for (size_t i = 0; i < len; i++) {
        unsigned char x = buf[i];
        if (i >= exclude_off && i < exclude_off + exclude_len)
            x = exclude_fill;
        crc = crc32_add(crc, x);
    }
    return crc;
}

uint64_t blkid_probe_get_size(blkid_probe pr) { return pr->size; }
unsigned int blkid_probe_get_sectorsize(blkid_probe pr) { return pr->sectorsize; }
const unsigned char *blkid_probe_get_buffer(blkid_probe pr, uint64_t off, size_t len)
{
    if (off > pr->size || len > pr->size - off)
        return NULL;
    return pr->data + off;
}
const unsigned char *blkid_probe_get_sector(blkid_probe pr, uint64_t lba)
{
    uint64_t off = lba * pr->sectorsize;
    if (off + pr->sectorsize > pr->size)
        return NULL;
    return pr->data + off;
}
int blkid_probe_verify_csum(blkid_probe pr, uint32_t crc, uint32_t expected)
{
    (void)pr;
    return crc == expected;
}
int blkid_partitions_get_flags(blkid_probe pr) { return pr->flags; }
int blkid_partitions_need_typeonly(blkid_probe pr) { (void)pr; return 0; }
int blkid_partitions_set_ptuuid(blkid_probe pr, unsigned char *uuid)
{
    (void)pr;
    (void)uuid;
    return 0;
}
blkid_partlist blkid_probe_get_partlist(blkid_probe pr) { return &pr->ls; }
blkid_parttable blkid_partlist_new_parttable(blkid_partlist ls, const char *type,
                                              uint64_t offset)
{
    (void)ls;
    (void)type;
    (void)offset;
    static struct fake_parttable tab;
    return &tab;
}
int blkid_parttable_set_uuid(blkid_parttable tab, const unsigned char *uuid)
{
    (void)tab;
    (void)uuid;
    return 0;
}
int blkid_partlist_increment_partno(blkid_partlist ls) { return ls->next_partno++; }
blkid_partition blkid_partlist_add_partition(blkid_partlist ls, blkid_parttable tab,
                                             uint64_t start, uint64_t size)
{
    (void)tab;
    if (ls->n >= 16)
        return NULL;
    struct fake_partition *p = &ls->parts[ls->n++];
    p->partno = blkid_partlist_increment_partno(ls);
    p->start = start;
    p->size = size;
    return p;
}
int blkid_partition_set_utf8name(blkid_partition par, unsigned char *name, size_t len,
                                 int enc)
{
    (void)par;
    (void)name;
    (void)len;
    (void)enc;
    return 0;
}
int blkid_partition_set_uuid(blkid_partition par, const unsigned char *uuid)
{
    (void)par;
    (void)uuid;
    return 0;
}
int blkid_partition_set_type_uuid(blkid_partition par, const unsigned char *uuid)
{
    (void)par;
    (void)uuid;
    return 0;
}
int blkid_partition_set_flags(blkid_partition par, uint64_t flags)
{
    (void)par;
    (void)flags;
    return 0;
}
void blkid_probe_use_wiper(blkid_probe pr, uint64_t off, size_t len)
{
    (void)pr;
    (void)off;
    (void)len;
}
int blkid_probe_set_magic(blkid_probe pr, uint64_t off, size_t len,
                          unsigned char *magic)
{
    (void)pr;
    (void)off;
    (void)len;
    (void)magic;
    return 0;
}
int mbr_is_valid_magic(const unsigned char *data)
{
    return data[510] == 0x55 && data[511] == 0xaa;
}
const struct dos_partition *mbr_get_partition(const unsigned char *data, int i)
{
    return (const struct dos_partition *)(data + 446 + 16 * i);
}
#define ul_debug(...) ((void)0)

#include "libblkid/src/partitions/gpt.c"

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        perror("open");
        return 2;
    }
    struct stat st;
    if (fstat(fd, &st)) {
        close(fd);
        return 2;
    }
    struct fake_probe pr;
    memset(&pr, 0, sizeof(pr));
    pr.size = st.st_size;
    pr.sectorsize = 512;
    pr.ls.next_partno = 1;
    pr.data = malloc(pr.size);
    if (!pr.data) {
        close(fd);
        return 2;
    }
    if (read(fd, pr.data, pr.size) != (ssize_t)pr.size) {
        close(fd);
        free(pr.data);
        return 2;
    }
    close(fd);
    int rc = probe_gpt_pt(&pr, NULL);
    printf("rc=%d partitions=%d\n", rc, pr.ls.n);
    for (int i = 0; i < pr.ls.n; i++)
        printf("%d %llu %llu\n", pr.ls.parts[i].partno,
               (unsigned long long)pr.ls.parts[i].start,
               (unsigned long long)pr.ls.parts[i].size);
    free(pr.data);
    return 0;
}
"""


def gpt_image(entries):
    """Build a 64-sector GPT disk; entries are (start_lba, ending_lba) or None."""
    image = bytearray(SECTOR * SECTORS)
    # Protective MBR with one 0xEE partition.
    image[446 + 4] = 0xEE
    image[446 + 8:446 + 12] = struct.pack("<I", 1)
    image[446 + 12:446 + 16] = struct.pack("<I", SECTORS - 1)
    image[510:512] = b"\x55\xaa"

    table = bytearray(128 * 128)
    for index, item in enumerate(entries):
        if item is None:
            continue
        start, end = item
        record = table[index * 128:(index + 1) * 128]
        record[0:16] = PARTITION_TYPE.bytes_le
        record[16:32] = uuid.UUID(int=index + 1).bytes_le
        struct.pack_into("<QQQ", record, 32, start, end, 0)
        table[index * 128:(index + 1) * 128] = record
    image[2 * SECTOR:2 * SECTOR + len(table)] = table

    header = bytearray(SECTOR)
    struct.pack_into("<8sIIIIQQQQ", header, 0, b"EFI PART", 0x00010000, 92, 0, 0,
                     1, SECTORS - 1, 34, SECTORS - 2)
    header[56:72] = uuid.UUID(int=0x1234).bytes_le
    struct.pack_into("<QIII", header, 72, 2, 128, 128,
                     zlib.crc32(table) & 0xFFFFFFFF)
    struct.pack_into("<I", header, 16, zlib.crc32(header[:92]) & 0xFFFFFFFF)
    image[SECTOR:2 * SECTOR] = header
    return bytes(image)


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class UtilLinuxGpt(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-util-linux-gpt.")
        cls.addClassCleanup(cls.tmp.cleanup)
        root = Path(cls.tmp.name)
        if hashlib.sha256(FIXTURE.read_bytes()).hexdigest() != FIXTURE_SHA256:
            raise AssertionError("fixture is not the unmodified util-linux 2.42.4 gpt.c")
        source = root / "libblkid/src/partitions/gpt.c"
        source.parent.mkdir(parents=True)
        shutil.copyfile(FIXTURE, source)
        result = subprocess.run(["patch", "-p1", "-N", "-i", str(PATCH)],
                                cwd=root, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(f"package patch does not apply:\n{result.stdout}{result.stderr}")
        (root / "partitions.h").write_text(PARTITIONS_H)
        (root / "crc32.h").write_text(CRC32_H)
        (root / "harness.c").write_text(HARNESS_C)
        cls.binary = root / "gpt-probe"
        cc = os.environ.get("CC", "cc")
        result = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                                 "-I", str(root), "-o", str(cls.binary),
                                 str(root / "harness.c")],
                                capture_output=True, text=True, timeout=60)
        if result.returncode:
            raise AssertionError(f"cannot compile gpt.c harness:\n{result.stderr}")
        cls.root = root

    def probe(self, entries):
        image = self.root / "gpt.img"
        image.write_bytes(gpt_image(entries))
        result = subprocess.run([str(self.binary), str(image)],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = result.stdout.splitlines()
        self.assertEqual(lines[0], "rc=0 partitions=1", result.stdout)
        fields = lines[1].split()
        self.assertEqual(len(lines), 2, result.stdout)
        return int(fields[1]), int(fields[2])

    def test_ending_before_starting_is_ignored(self):
        # Entry 0 has ending_lba < starting_lba; entry 1 is in the usable range.
        self.assertEqual(self.probe([(40, 35), (40, 50)]), (40, 11))

    def test_single_sector_partition_still_works(self):
        self.assertEqual(self.probe([(34, 34)]), (34, 1))

    def test_recipe_declares_the_backport(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        self.assertIn("version=2.42.4", recipe)
        self.assertRegex(recipe, r"(?m)^release=([0-9]+)$")


if __name__ == "__main__":
    unittest.main()
