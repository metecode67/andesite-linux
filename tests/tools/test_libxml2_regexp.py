"""Check the libxml2 2.15.4 xmlregexp inputStack null-dereference backport.

The recipe patches xmlregexp.c for CVE-2026-156182 (GNOME libxml2 issue #1256).
xmlRegExecPushStringInternal() entered its multiple-input-sequence loop and
read exec->inputStack without allocating it when the state had one transition.
This test applies the package patch to the unmodified 2.15.4 xmlregexp.c
fixture, compiles it with minimal libxml stubs, and runs the crashing
xmlRegExecPushString2(exec, "x", "\x02", NULL) reproduction.
"""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/libxml2"
PATCH = PACKAGE / "xmlregexp-inputstack-null.patch"
FIXTURE = Path(__file__).with_name("libxml2-2.15.4-xmlregexp.c")
FIXTURE_SHA256 = "3b2ba46567d52d898864b9c3b7478066c25720cbb9ad69f5961f6b329cd64aaf"

HARNESS_C = r'''#include <stdio.h>
#include <libxml/xmlregexp.h>

int main(void)
{
    xmlRegexpPtr comp = xmlRegexpCompile((const xmlChar *)"\\P{P}{2}");
    if (comp == NULL) {
        fprintf(stderr, "compile failed\n");
        return 2;
    }
    xmlRegExecCtxtPtr exec = xmlRegNewExecCtxt(comp, NULL, NULL);
    if (exec == NULL) {
        xmlRegFreeRegexp(comp);
        fprintf(stderr, "exec context failed\n");
        return 3;
    }
    int ret = xmlRegExecPushString2(exec, (const xmlChar *)"x",
                                    (const xmlChar *)"\x02", NULL);
    printf("ret=%d\n", ret);
    xmlRegFreeExecCtxt(exec);
    xmlRegFreeRegexp(comp);
    return 0;
}
'''

STUBS = {
    'libxml.h': r'''#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#define XML_HIDDEN
#define ATTRIBUTE_UNUSED __attribute__((unused))
#define XML_INLINE inline
#define XML_PTR_TO_INT(p) ((intptr_t)(p))
#define XML_INT_TO_PTR(i) ((void *)(intptr_t)(i))
#define XMLPUBFUN
#define XMLPUBVAR
#define XML_DEPRECATED
#define LIBXML_REGEXP_ENABLED
#define LIBXML_AUTOMATA_ENABLED
''',
    'include/libxml/xmlversion.h': r'''#pragma once
#define LIBXML_REGEXP_ENABLED
#define LIBXML_AUTOMATA_ENABLED
#define XMLPUBFUN
#define XMLPUBVAR
#define XML_DEPRECATED
''',
    'include/libxml/xmlstring.h': r'''#pragma once
#include <stddef.h>
typedef unsigned char xmlChar;
''',
    'include/libxml/tree.h': r'''#pragma once
#include <stddef.h>
#include <stdio.h>
#include <libxml/xmlstring.h>
typedef struct _xmlChSRange { unsigned short low, high; } xmlChSRange;
typedef struct _xmlChLRange { unsigned int low, high; } xmlChLRange;
typedef struct _xmlChRangeGroup { int nbShortRange, nbLongRange; const xmlChSRange *shortRange; const xmlChLRange *longRange; } xmlChRangeGroup;
typedef struct _xmlError xmlError;
typedef void (*xmlGenericErrorFunc)(void *ctx, const char *msg, ...);
typedef void (*xmlStructuredErrorFunc)(void *userData, xmlError *error);
typedef enum { XML_ERR_OK=0, XML_ERR_WARNING=1, XML_ERR_ERROR=2, XML_ERR_FATAL=3 } xmlErrorLevel;
#define XML_REGEXP_COMPILE_ERROR 1450
#define XML_FROM_REGEXP 15
#define XML_ERR_NO_MEMORY 2
#define XML_PARSER_EOF 0
void *xmlMalloc(size_t size);
void *xmlRealloc(void *ptr, size_t size);
void xmlFree(void *ptr);
char *xmlStrdup(const xmlChar *cur);
char *xmlStrndup(const xmlChar *cur, int len);
int xmlStrEqual(const xmlChar *str1, const xmlChar *str2);
const xmlChar *xmlStrchr(const xmlChar *str, xmlChar val);
int xmlGetUTF8Char(const unsigned char *utf, int *len);
int xmlCharInRange(unsigned int val, const xmlChRangeGroup *group);
''',
    'include/libxml/parserInternals.h': r'''#pragma once
#include <libxml/tree.h>
#define IS_CHAR(c) 1
#define IS_LETTER(c) xmlUCSIsCatL(c)
#define IS_DIGIT(c) xmlUCSIsCatNd(c)
#define IS_COMBINING(c) xmlUCSIsCatM(c)
#define IS_EXTENDER(c) 0
''',
    'include/libxml/xmlregexp.h': r'''/**
 * @file
 * 
 * @brief Regular expressions
 * 
 * A regular expression engine used for DTD and XML Schema
 * validation.
 *
 * @copyright See Copyright for the status of this software.
 *
 * @author Daniel Veillard
 */

#ifndef __XML_REGEXP_H__
#define __XML_REGEXP_H__

#include <stdio.h>
#include <libxml/xmlversion.h>
#include <libxml/xmlstring.h>

#ifdef LIBXML_REGEXP_ENABLED

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A libxml regular expression
 */
typedef struct _xmlRegexp xmlRegexp;
typedef xmlRegexp *xmlRegexpPtr;

/**
 * A libxml progressive regular expression evaluation context
 */
typedef struct _xmlRegExecCtxt xmlRegExecCtxt;
typedef xmlRegExecCtxt *xmlRegExecCtxtPtr;

/*
 * The POSIX like API
 */
XMLPUBFUN xmlRegexp *
		    xmlRegexpCompile	(const xmlChar *regexp);
XMLPUBFUN void			 xmlRegFreeRegexp(xmlRegexp *regexp);
XMLPUBFUN int
		    xmlRegexpExec	(xmlRegexp *comp,
					 const xmlChar *value);
XML_DEPRECATED
XMLPUBFUN void
		    xmlRegexpPrint	(FILE *output,
					 xmlRegexp *regexp);
XMLPUBFUN int
		    xmlRegexpIsDeterminist(xmlRegexp *comp);

/**
 * Callback function when doing a transition in the automata
 *
 * @param exec  the regular expression context
 * @param token  the current token string
 * @param transdata  transition data
 * @param inputdata  input data
 */
typedef void (*xmlRegExecCallbacks) (xmlRegExecCtxt *exec,
	                             const xmlChar *token,
				     void *transdata,
				     void *inputdata);

/*
 * The progressive API
 */
XML_DEPRECATED
XMLPUBFUN xmlRegExecCtxt *
		    xmlRegNewExecCtxt	(xmlRegexp *comp,
					 xmlRegExecCallbacks callback,
					 void *data);
XML_DEPRECATED
XMLPUBFUN void
		    xmlRegFreeExecCtxt	(xmlRegExecCtxt *exec);
XML_DEPRECATED
XMLPUBFUN int
		    xmlRegExecPushString(xmlRegExecCtxt *exec,
					 const xmlChar *value,
					 void *data);
XML_DEPRECATED
XMLPUBFUN int
		    xmlRegExecPushString2(xmlRegExecCtxt *exec,
					 const xmlChar *value,
					 const xmlChar *value2,
					 void *data);

XML_DEPRECATED
XMLPUBFUN int
		    xmlRegExecNextValues(xmlRegExecCtxt *exec,
					 int *nbval,
					 int *nbneg,
					 xmlChar **values,
					 int *terminal);
XML_DEPRECATED
XMLPUBFUN int
		    xmlRegExecErrInfo	(xmlRegExecCtxt *exec,
					 const xmlChar **string,
					 int *nbval,
					 int *nbneg,
					 xmlChar **values,
					 int *terminal);

#ifdef __cplusplus
}
#endif

#endif /* LIBXML_REGEXP_ENABLED */

#endif /*__XML_REGEXP_H__ */
''',
    'include/libxml/xmlautomata.h': r'''/**
 * @file
 * 
 * @brief API to build regexp automata
 * 
 * These are internal functions and shouldn't be used.
 *
 * @copyright See Copyright for the status of this software.
 *
 * @author Daniel Veillard
 */

#ifndef __XML_AUTOMATA_H__
#define __XML_AUTOMATA_H__

#include <libxml/xmlversion.h>

#ifdef LIBXML_REGEXP_ENABLED

#include <libxml/xmlstring.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A libxml automata description
 *
 * It can be compiled into a regexp
 */
typedef struct _xmlAutomata xmlAutomata;
typedef xmlAutomata *xmlAutomataPtr;

/**
 * A state in the automata description
 */
typedef struct _xmlAutomataState xmlAutomataState;
typedef xmlAutomataState *xmlAutomataStatePtr;

/*
 * Building API
 */
XML_DEPRECATED
XMLPUBFUN xmlAutomata *
		    xmlNewAutomata		(void);
XML_DEPRECATED
XMLPUBFUN void
		    xmlFreeAutomata		(xmlAutomata *am);

XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataGetInitState	(xmlAutomata *am);
XML_DEPRECATED
XMLPUBFUN int
		    xmlAutomataSetFinalState	(xmlAutomata *am,
						 xmlAutomataState *state);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewState		(xmlAutomata *am);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewTransition	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewTransition2	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 const xmlChar *token2,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
                    xmlAutomataNewNegTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 const xmlChar *token2,
						 void *data);

XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewCountTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 int min,
						 int max,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewCountTrans2	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 const xmlChar *token2,
						 int min,
						 int max,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewOnceTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 int min,
						 int max,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewOnceTrans2	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 const xmlChar *token,
						 const xmlChar *token2,
						 int min,
						 int max,
						 void *data);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewAllTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 int lax);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewEpsilon	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewCountedTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 int counter);
XML_DEPRECATED
XMLPUBFUN xmlAutomataState *
		    xmlAutomataNewCounterTrans	(xmlAutomata *am,
						 xmlAutomataState *from,
						 xmlAutomataState *to,
						 int counter);
XML_DEPRECATED
XMLPUBFUN int
		    xmlAutomataNewCounter	(xmlAutomata *am,
						 int min,
						 int max);

XML_DEPRECATED
XMLPUBFUN struct _xmlRegexp *
		    xmlAutomataCompile		(xmlAutomata *am);
XML_DEPRECATED
XMLPUBFUN int
		    xmlAutomataIsDeterminist	(xmlAutomata *am);

#ifdef __cplusplus
}
#endif

#endif /* LIBXML_REGEXP_ENABLED */

#endif /* __XML_AUTOMATA_H__ */
''',
    'include/private/error.h': r'''#pragma once
#include <stdarg.h>
#include "libxml/tree.h"
void xmlRaiseMemoryError(xmlStructuredErrorFunc s, xmlGenericErrorFunc c, void *d, int domain, xmlError *e);
int xmlRaiseError(xmlStructuredErrorFunc schannel, xmlGenericErrorFunc channel, void *data, void *ctx, void *node, int domain, int code, xmlErrorLevel level, const char *file, int line, const char *str1, const char *str2, const char *str3, int int1, int col, const char *msg, ...);
''',
    'include/private/memory.h': r'''#pragma once
#include <stdint.h>
#include <limits.h>
#include <stddef.h>
#ifndef SIZE_MAX
#define SIZE_MAX ((size_t)-1)
#endif
#define XML_MAX_ITEMS 1000000000
static inline int xmlGrowCapacity(int capacity, size_t elemSize, int min, int max) {
    int extra;
    if (capacity <= 0) return min;
    if ((capacity >= max) || ((size_t) capacity > SIZE_MAX / 2 / elemSize)) return -1;
    extra = (capacity + 1) / 2;
    if (capacity > max - extra) return max;
    return capacity + extra;
}
''',
    'include/private/regexp.h': r'''#pragma once
#define XML_REGEXP_OK 0
#define XML_REGEXP_NOT_FOUND (-1)
#define XML_REGEXP_INTERNAL_ERROR (-4)
#define XML_REGEXP_OUT_OF_MEMORY (-5)
#define XML_REGEXP_INTERNAL_LIMIT (-6)
#define XML_REGEXP_INVALID_UTF8 (-7)
''',
    'codegen/unicode.inc': r'''static const xmlUnicodeRange xmlUnicodeBlocks[] = {
    {"Basic Latin", {0, 0, NULL, NULL}}
};
static int xmlUCSIsCatC(int code) { (void)code; return 0; }
static int xmlUCSIsCatCc(int code) { (void)code; return 0; }
static int xmlUCSIsCatCf(int code) { (void)code; return 0; }
static int xmlUCSIsCatCo(int code) { (void)code; return 0; }
static int xmlUCSIsCatL(int code) { (void)code; return 0; }
static int xmlUCSIsCatLl(int code) { (void)code; return 0; }
static int xmlUCSIsCatLm(int code) { (void)code; return 0; }
static int xmlUCSIsCatLo(int code) { (void)code; return 0; }
static int xmlUCSIsCatLt(int code) { (void)code; return 0; }
static int xmlUCSIsCatLu(int code) { (void)code; return 0; }
static int xmlUCSIsCatM(int code) { (void)code; return 0; }
static int xmlUCSIsCatMc(int code) { (void)code; return 0; }
static int xmlUCSIsCatMe(int code) { (void)code; return 0; }
static int xmlUCSIsCatMn(int code) { (void)code; return 0; }
static int xmlUCSIsCatN(int code) { (void)code; return 0; }
static int xmlUCSIsCatNd(int code) { (void)code; return 0; }
static int xmlUCSIsCatNl(int code) { (void)code; return 0; }
static int xmlUCSIsCatNo(int code) { (void)code; return 0; }
static int xmlUCSIsCatP(int code) { (void)code; return 0; }
static int xmlUCSIsCatPc(int code) { (void)code; return 0; }
static int xmlUCSIsCatPd(int code) { (void)code; return 0; }
static int xmlUCSIsCatPe(int code) { (void)code; return 0; }
static int xmlUCSIsCatPf(int code) { (void)code; return 0; }
static int xmlUCSIsCatPi(int code) { (void)code; return 0; }
static int xmlUCSIsCatPo(int code) { (void)code; return 0; }
static int xmlUCSIsCatPs(int code) { (void)code; return 0; }
static int xmlUCSIsCatS(int code) { (void)code; return 0; }
static int xmlUCSIsCatSc(int code) { (void)code; return 0; }
static int xmlUCSIsCatSk(int code) { (void)code; return 0; }
static int xmlUCSIsCatSm(int code) { (void)code; return 0; }
static int xmlUCSIsCatSo(int code) { (void)code; return 0; }
static int xmlUCSIsCatZ(int code) { (void)code; return 0; }
static int xmlUCSIsCatZl(int code) { (void)code; return 0; }
static int xmlUCSIsCatZp(int code) { (void)code; return 0; }
static int xmlUCSIsCatZs(int code) { (void)code; return 0; }
''',
    'runtime.c': r'''#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include "libxml.h"
#include "libxml/tree.h"
void *xmlMalloc(size_t n) { return malloc(n); }
void *xmlRealloc(void *p, size_t n) { return realloc(p, n); }
void xmlFree(void *p) { free(p); }
char *xmlStrndup(const xmlChar *cur, int len) {
    if (!cur || len < 0) return NULL;
    xmlChar *r = xmlMalloc((size_t)len + 1);
    if (!r) return NULL;
    memcpy(r, cur, len); r[len] = 0; return (char *)r;
}
char *xmlStrdup(const xmlChar *cur) {
    if (!cur) return NULL;
    return xmlStrndup(cur, (int)strlen((const char *)cur));
}
int xmlStrEqual(const xmlChar *a, const xmlChar *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    return strcmp((const char *)a, (const char *)b) == 0;
}
const xmlChar *xmlStrchr(const xmlChar *s, xmlChar c) {
    if (!s) return NULL;
    while (*s) { if (*s == c) return s; s++; }
    return NULL;
}
int xmlGetUTF8Char(const unsigned char *utf, int *len) {
    unsigned int c;
    if (!utf || !len) goto error;
    c = utf[0];
    if (c < 0x80) { if (*len < 1) goto error; *len = 1; }
    else {
        if ((*len < 2) || ((utf[1] & 0xc0) != 0x80)) goto error;
        if (c < 0xe0) {
            if (c < 0xc2) goto error;
            *len = 2; c = ((c & 0x1f) << 6) | (utf[1] & 0x3f);
        } else {
            if ((*len < 3) || ((utf[2] & 0xc0) != 0x80)) goto error;
            if (c < 0xf0) {
                *len = 3; c = ((c & 0xf) << 12) | ((utf[1] & 0x3f) << 6) | (utf[2] & 0x3f);
                if ((c < 0x800) || ((c >= 0xd800) && (c < 0xe000))) goto error;
            } else {
                if ((*len < 4) || ((utf[3] & 0xc0) != 0x80)) goto error;
                *len = 4; c = ((c & 7) << 18) | ((utf[1] & 0x3f) << 12) | ((utf[2] & 0x3f) << 6) | (utf[3] & 0x3f);
                if ((c < 0x10000) || (c >= 0x110000)) goto error;
            }
        }
    }
    return (int)c;
error:
    if (len) *len = 0;
    return -1;
}
int xmlCharInRange(unsigned int val, const xmlChRangeGroup *r) {
    if (!r) return 0;
    if (val < 0x10000) {
        for (int i = 0; i < r->nbShortRange; i++)
            if (val >= r->shortRange[i].low && val <= r->shortRange[i].high) return 1;
    } else {
        for (int i = 0; i < r->nbLongRange; i++)
            if (val >= r->longRange[i].low && val <= r->longRange[i].high) return 1;
    }
    return 0;
}
int xmlRaiseError(xmlStructuredErrorFunc s, xmlGenericErrorFunc c, void *d, void *ctx, void *node,
                  int domain, int code, xmlErrorLevel level, const char *file, int line,
                  const char *str1, const char *str2, const char *str3, int int1, int col,
                  const char *msg, ...) {
    (void)s;(void)c;(void)d;(void)ctx;(void)node;(void)domain;(void)code;(void)level;
    (void)file;(void)line;(void)str1;(void)str2;(void)str3;(void)int1;(void)col;(void)msg;
    return 0;
}
void xmlRaiseMemoryError(xmlStructuredErrorFunc s, xmlGenericErrorFunc c, void *d, int domain, xmlError *e) {
    (void)s;(void)c;(void)d;(void)domain;(void)e;
}
''',
}


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class Libxml2Regexp(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-libxml2-regexp.")
        cls.addClassCleanup(cls.tmp.cleanup)
        root = Path(cls.tmp.name)
        if hashlib.sha256(FIXTURE.read_bytes()).hexdigest() != FIXTURE_SHA256:
            raise AssertionError("fixture is not the unmodified libxml2 2.15.4 xmlregexp.c")
        shutil.copyfile(FIXTURE, root / "xmlregexp.c")
        patched = subprocess.run(["patch", "-p1", "-N", "-i", str(PATCH)], cwd=root,
                                 capture_output=True, text=True, timeout=30)
        if patched.returncode:
            raise AssertionError(f"package patch does not apply:\n{patched.stdout}{patched.stderr}")
        for name, text in STUBS.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        (root / "harness.c").write_text(HARNESS_C)
        cls.binary = root / "repro"
        cc = os.environ.get("CC", "cc")
        built = subprocess.run(
            [cc, "-O0", "-w", "-I", str(root / "include"), "-I", str(root),
             str(root / "harness.c"), str(root / "xmlregexp.c"), str(root / "runtime.c"),
             "-o", str(cls.binary)],
            capture_output=True, text=True, timeout=60)
        if built.returncode:
            raise AssertionError(f"cannot compile xmlregexp.c harness:\n{built.stderr}")

    def test_regexp_push2_returns_without_crashing(self):
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        match = re.search(r"^ret=(-?\d+)$", result.stdout, re.M)
        self.assertIsNotNone(match, result.stdout)
        self.assertLessEqual(int(match.group(1)), 0, result.stdout)

    def test_recipe_pins_release_with_patch(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        self.assertIn("version=2.15.4", recipe)
        match = re.search(r"(?m)^release=(\d+)$", recipe)
        self.assertIsNotNone(match, recipe)
        self.assertGreaterEqual(int(match.group(1)), 3)
        self.assertTrue(PATCH.is_file())


if __name__ == "__main__":
    unittest.main()
