# The loader passes over libraries for glibc that the environment offers: test-loader.sh LIBC.SO
set -e
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/other" "$t/ours"
echo 'int here(void) { return WHERE; }' > "$t/x.c"
echo 'int here(void); int main(void) { return here(); }' > "$t/main.c"
library() { gcc -shared -nostdlib -fPIC -Wl,--no-as-needed "$@"; }
library -DWHERE=1 -Wl,-soname,libc.so.6 -o "$t/other/libc.so.6" "$t/x.c"
library -DWHERE=1 -Wl,-soname,libx.so -o "$t/other/libx.so" "$t/x.c" "$t/other/libc.so.6"
library -DWHERE=0 -Wl,-soname,libx.so -o "$t/ours/libx.so" "$t/x.c"
gcc -o "$t/main" "$t/main.c" "$t/ours/libx.so"
LD_LIBRARY_PATH=$t/other:$t/ours "$1" "$t/main"
LD_PRELOAD=$t/other/libx.so LD_LIBRARY_PATH=$t/ours "$1" "$t/main"
library -DWHERE=3 -Wl,-soname,liby.so -o "$t/ours/liby.so" "$t/x.c"
! LD_PRELOAD=$t/ours/liby.so LD_LIBRARY_PATH=$t/ours "$1" "$t/main"  # one that fits still counts
