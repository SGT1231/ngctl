#include <ngctl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "graph.c"

int csock = 3;
int dsock = -1;

static struct nodeinfo *g_nodes = NULL;
static int g_num_nodes = 0;

struct edge { ng_ID_t a, b; const char *ha, *hb; };
static struct edge *g_edges = NULL;
static int g_num_edges = 0;

static int call_count = 0;

void
set_graph(struct nodeinfo *nodes, int nnodes, struct edge *edges, int nedges)
{
	g_nodes = nodes;
	g_num_nodes = nnodes;
	g_edges = edges;
	g_num_edges = nedges;
	call_count = 0;
}

int
NgSendMsg(int cs, const char *path, int cookie, int cmd,
    const void *arg, size_t arglen)
{
	(void)cs; (void)path; (void)cookie; (void)arg; (void)arglen;
	call_count++;
	return (0);
}

int
NgRecvMsg(int cs, struct ng_mesg *r, size_t len, char *path)
{
	(void)cs; (void)path;
	memset(r, 0, sizeof(*r));

	if (call_count == 1) {
		struct namelist *nl = (struct namelist *)r->data;
		size_t need = sizeof(struct namelist) +
		    g_num_nodes * sizeof(struct nodeinfo);
		if (len < sizeof(*r) + need)
			return (-1);
		nl->numnames = g_num_nodes;
		memcpy(nl->nodeinfo, g_nodes,
		    g_num_nodes * sizeof(struct nodeinfo));
		r->header.arglen = need;
		return (sizeof(*r) + need);
	} else {
		struct hooklist *hl = (struct hooklist *)r->data;
		ng_ID_t id = g_nodes[(call_count - 2) % g_num_nodes].id;
		int i, ne = 0;
		size_t need;

		for (i = 0; i < g_num_edges; i++)
			if (g_edges[i].a == id || g_edges[i].b == id)
				ne++;
		need = sizeof(struct hooklist) + ne * sizeof(struct linkinfo);
		if (len < sizeof(*r) + need)
			return (-1);
		hl->nodeinfo.id = id;
		hl->nodeinfo.hooks = ne;
		ne = 0;
		for (i = 0; i < g_num_edges; i++) {
			if (g_edges[i].a == id) {
				hl->link[ne].nodeinfo.id = g_edges[i].b;
				strlcpy(hl->link[ne].ourhook,
				    g_edges[i].ha, NG_HOOKSIZ);
				strlcpy(hl->link[ne].peerhook,
				    g_edges[i].hb, NG_HOOKSIZ);
				ne++;
			} else if (g_edges[i].b == id) {
				hl->link[ne].nodeinfo.id = g_edges[i].a;
				strlcpy(hl->link[ne].ourhook,
				    g_edges[i].hb, NG_HOOKSIZ);
				strlcpy(hl->link[ne].peerhook,
				    g_edges[i].ha, NG_HOOKSIZ);
				ne++;
			}
		}
		r->header.arglen = need;
		return (sizeof(*r) + need);
	}
}

size_t
strlcpy(char *dst, const char *src, size_t sz)
{
	size_t n = strlen(src);
	if (sz > 0) {
		size_t c = n < sz ? n : sz - 1;
		memcpy(dst, src, c);
		dst[c] = '\0';
	}
	return (n);
}

static void
run_case(const char *name, struct nodeinfo *nodes, int nnodes,
    struct edge *edges, int nedges)
{
	const char *av[] = { "graph" };

	printf("=== %s ===\n", name);
	set_graph(nodes, nnodes, edges, nedges);
	(void)GraphCmd(1, av);
}

int
main(void)
{
	struct nodeinfo case_a[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "tee", 0x2000, 0 },
		{ "C", "echo", 0x3000, 0 },
	};
	struct edge case_a_e[] = {
		{ 0x1000, 0x2000, "a_out", "b_in" },
		{ 0x2000, 0x3000, "b_out", "c_in" },
	};

	struct nodeinfo case_b[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "tee", 0x2000, 0 },
		{ "C", "echo", 0x3000, 0 },
		{ "D", "echo", 0x4000, 0 },
	};
	struct edge case_b_e[] = {
		{ 0x1000, 0x2000, "raw", "input" },
		{ 0x2000, 0x3000, "left", "input" },
		{ 0x2000, 0x4000, "right", "input" },
	};

	struct nodeinfo case_c[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "tee", 0x2000, 0 },
		{ "C", "echo", 0x3000, 0 },
		{ "D", "tee", 0x4000, 0 },
		{ "E", "echo", 0x5000, 0 },
		{ "F", "echo", 0x6000, 0 },
	};
	struct edge case_c_e[] = {
		{ 0x1000, 0x2000, "raw", "input" },
		{ 0x2000, 0x3000, "left", "input" },
		{ 0x2000, 0x4000, "right", "input" },
		{ 0x4000, 0x5000, "left", "input" },
		{ 0x4000, 0x6000, "right", "input" },
	};

	struct nodeinfo case_d[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "tee", 0x2000, 0 },
		{ "C", "echo", 0x3000, 0 },
	};
	struct edge case_d_e[] = {
		{ 0x2000, 0x3000, "b_out", "c_in" },
	};

	struct nodeinfo case_e[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "tee", 0x2000, 0 },
		{ "C", "tee", 0x3000, 0 },
		{ "D", "tee", 0x4000, 0 },
	};
	struct edge case_e_e[] = {
		{ 0x1000, 0x2000, "ab", "ba" },
		{ 0x2000, 0x3000, "bc", "cb" },
		{ 0x3000, 0x4000, "cd", "dc" },
		{ 0x4000, 0x1000, "da", "ad" },
	};

	struct nodeinfo case_f[] = {
		{ "A", "socket", 0x1000, 0 },
		{ "B", "socket", 0x2000, 0 },
		{ "C", "tee", 0x3000, 0 },
	};
	struct edge case_f_e[] = {
		{ 0x1000, 0x3000, "a_out", "c_in" },
		{ 0x2000, 0x3000, "b_out", "c_in2" },
	};

	struct nodeinfo case_g[] = {
		{ "socket", "socket", 0x1000, 0 },
		{ "tee", "tee", 0x2000, 0 },
		{ "echo1", "echo", 0x3000, 0 },
		{ "echo2", "echo", 0x4000, 0 },
		{ "re0", "ether", 0x5000, 0 },
	};
	struct edge case_g_e[] = {
		{ 0x1000, 0x2000, "raw", "input" },
		{ 0x2000, 0x3000, "left", "input" },
		{ 0x2000, 0x4000, "right", "input" },
	};

	run_case("A: linear", case_a, 3, case_a_e, 2);
	run_case("B: tee branch", case_b, 4, case_b_e, 3);
	run_case("C: multi-level branch", case_c, 6, case_c_e, 5);
	run_case("D: isolated", case_d, 3, case_d_e, 1);
	run_case("E: cycle", case_e, 4, case_e_e, 4);
	run_case("F: confluence", case_f, 3, case_f_e, 2);
	run_case("G: socket-tee-echo + isolated re0", case_g, 5, case_g_e, 3);

	return (0);
}
