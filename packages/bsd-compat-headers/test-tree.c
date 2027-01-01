#include <sys/tree.h>
/* musl uses __unused as a field name; tree.h must not redefine it. */
#include <sys/stat.h>

struct node {
	int key;
	RB_ENTRY(node) rb;
	SPLAY_ENTRY(node) sp;
};
static int compare(struct node *a, struct node *b)
{
	return (a->key > b->key) - (a->key < b->key);
}
RB_HEAD(rtree, node);
RB_PROTOTYPE_STATIC(rtree, node, rb, compare)
RB_GENERATE_STATIC(rtree, node, rb, compare)
SPLAY_HEAD(stree, node);
SPLAY_PROTOTYPE(stree, node, sp, compare)
SPLAY_GENERATE(stree, node, sp, compare)

int main(void)
{
	struct node nodes[17] = {0};
	struct rtree r = RB_INITIALIZER(&r);
	struct stree s = SPLAY_INITIALIZER(&s);
	for (int i = 0; i < 17; ++i) {
		struct node *n = &nodes[(7 * i) % 17];
		n->key = (int)(n - nodes);
		if (RB_INSERT(rtree, &r, n) || SPLAY_INSERT(stree, &s, n))
			return 1;
	}
	for (int i = 0; i < 17; ++i) {
		struct node *n = &nodes[i];
		if (RB_MIN(rtree, &r) != n || SPLAY_MIN(stree, &s) != n ||
		    RB_FIND(rtree, &r, n) != n || SPLAY_FIND(stree, &s, n) != n ||
		    RB_REMOVE(rtree, &r, n) != n || SPLAY_REMOVE(stree, &s, n) != n)
			return 2;
	}
	return !RB_EMPTY(&r) || !SPLAY_EMPTY(&s);
}
