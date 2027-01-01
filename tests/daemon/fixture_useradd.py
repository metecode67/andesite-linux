"""Deterministic useradd defaults for the generated daemon-test prefix."""

SKELETON_FILE = ".andesite-fixture-skeleton"
SKELETON_CONTENT = "andesited synthetic home skeleton\n"


def write_useradd_defaults(put):
    # With shadow's -P option, an explicit SKEL entry is prefixed when
    # the defaults file is read. The compiled-in fallback need not be.
    # Use only a generated private skeleton, never the host's /etc/skel.
    put("etc/default/useradd", "SHELL=/bin/bash\nHOME=/home\nSKEL=/etc/skel\n")
    put("etc/skel/" + SKELETON_FILE, SKELETON_CONTENT)
