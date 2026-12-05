/*
 * graph.c
 *
 * Copyright (c) 2026 Ibaraki University
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include "ngctl.h"

#define UNNAMED		"<unnamed>"

/* Layout constants */
#define BOX_H		4	/* node box height in rows */
#define GAP		5	/* rows between a parent bottom and child top */
#define CHILD_GAP	6	/* min columns between child subtrees */
#define HMARGIN		4	/* canvas horizontal margin */
#define VMARGIN		4	/* canvas vertical margin */
#define COMP_GAP	8	/* columns between disconnected components */
#define CROSS_VOFFSET	2	/* rows from source box for cross edges */

/* Internal graph structures */
struct gnode {
	struct nodeinfo	 info;
	int		 visited;
	int		 comp;
	int		 parent;
	int		*children;
	int		 nchildren;
	int		 cap_children;
	int		 subtree_w;
	int		 cx;		/* center column */
	int		 y;		/* top row */
	int		 left;
	int		 right;
	int		 level;
	int		*adj;
	int		 nadj;
	int		 cap_adj;
};

struct gedge {
	ng_ID_t		 id1;		/* origin node id */
	ng_ID_t		 id2;		/* peer node id */
	char		 hook1[NG_HOOKSIZ];
	char		 hook2[NG_HOOKSIZ];
	int		 tree;		/* 1 if used in DFS tree */
	int		 parent;	/* node index, if tree */
	int		 child;		/* node index, if tree */
	char		 hook_parent[NG_HOOKSIZ];
	char		 hook_child[NG_HOOKSIZ];
};

static struct gnode	*nodes = NULL;
static int		 num_nodes = 0;
static int		 cap_nodes = 0;

static struct gedge	*edges = NULL;
static int		 num_edges = 0;
static int		 cap_edges = 0;

static int		 box_width = 0;
static int		 box_inner_w = 0;
static int		 comp_count = 0;
static int		 next_comp_x = 0;

static char		**canvas = NULL;
static int		 canvas_rows = 0;
static int		 canvas_cols = 0;

static int	 GraphCmd(int ac, const char **av);

const struct ngcmd graph_cmd = {
	GraphCmd,
	"graph",
	"Show ASCII graph of all nodes and hooks",
	"The graph command displays the current netgraph topology as an "
	"ASCII art diagram. Nodes are arranged in levels and connected "
	"by labelled vertical/horizontal lines; branches are shown "
	"side-by-side and cycles are routed around existing nodes.",
	{ NULL }
};

/*
 * Compare two graph nodes by id.
 */
static int
node_compare(const void *a, const void *b)
{
	const struct gnode *na = a;
	const struct gnode *nb = b;

	if (na->info.id < nb->info.id)
		return (-1);
	if (na->info.id > nb->info.id)
		return (1);
	return (0);
}

/*
 * Find a node by id.
 */
static struct gnode *
find_node(ng_ID_t id)
{
	int i;

	for (i = 0; i < num_nodes; i++)
		if (nodes[i].info.id == id)
			return (&nodes[i]);
	return (NULL);
}

/*
 * Add a node to the node list if not already present.
 */
static struct gnode *
add_node(const struct nodeinfo *info)
{
	struct gnode *gn;

	if ((gn = find_node(info->id)) != NULL)
		return (gn);

	if (num_nodes >= cap_nodes) {
		int newcap = cap_nodes == 0 ? 16 : cap_nodes * 2;
		struct gnode *newnodes;

		newnodes = realloc(nodes, newcap * sizeof(*newnodes));
		if (newnodes == NULL) {
			warn("realloc");
			return (NULL);
		}
		nodes = newnodes;
		cap_nodes = newcap;
	}
	gn = &nodes[num_nodes++];
	memset(gn, 0, sizeof(*gn));
	memcpy(&gn->info, info, sizeof(*info));
	gn->info.name[NG_NODESIZ - 1] = '\0';
	gn->info.type[NG_TYPESIZ - 1] = '\0';
	gn->parent = -1;
	return (gn);
}

/*
 * Add an undirected edge if the reverse has not already been recorded.
 */
static int
add_edge(ng_ID_t id1, ng_ID_t id2, const char *h1, const char *h2)
{
	int i;
	struct gedge *e;

	for (i = 0; i < num_edges; i++) {
		e = &edges[i];
		if (e->id1 == id1 && e->id2 == id2 &&
		    strcmp(e->hook1, h1) == 0 && strcmp(e->hook2, h2) == 0)
			return (0);
		if (e->id1 == id2 && e->id2 == id1 &&
		    strcmp(e->hook1, h2) == 0 && strcmp(e->hook2, h1) == 0)
			return (0);
	}

	if (num_edges >= cap_edges) {
		int newcap = cap_edges == 0 ? 16 : cap_edges * 2;
		struct gedge *newedges;

		newedges = realloc(edges, newcap * sizeof(*newedges));
		if (newedges == NULL) {
			warn("realloc");
			return (-1);
		}
		edges = newedges;
		cap_edges = newcap;
	}
	e = &edges[num_edges++];
	memset(e, 0, sizeof(*e));
	e->id1 = id1;
	e->id2 = id2;
	strlcpy(e->hook1, h1, sizeof(e->hook1));
	strlcpy(e->hook2, h2, sizeof(e->hook2));
	e->parent = -1;
	e->child = -1;
	return (0);
}

/*
 * Free all graph data.
 */
static void
free_graph(void)
{
	int i;

	if (nodes != NULL) {
		for (i = 0; i < num_nodes; i++) {
			free(nodes[i].children);
			free(nodes[i].adj);
		}
	}
	free(nodes);
	nodes = NULL;
	num_nodes = 0;
	cap_nodes = 0;

	free(edges);
	edges = NULL;
	num_edges = 0;
	cap_edges = 0;

	box_width = 0;
	box_inner_w = 0;
	comp_count = 0;
	next_comp_x = 0;
}

/*
 * Send a generic netgraph message and receive the reply, growing the
 * receive buffer as needed based on the returned arglen.
 */
static int
send_recv_msg(const char *path, int cmd, struct ng_mesg **resp, size_t *rlen)
{
	size_t bufsiz = 16 * 1024;
	struct ng_mesg *r;
	int len;

	for (;;) {
		r = malloc(bufsiz);
		if (r == NULL) {
			warn("malloc");
			return (-1);
		}
		if (NgSendMsg(csock, path, NGM_GENERIC_COOKIE,
		    cmd, NULL, 0) < 0) {
			warn("send msg");
			free(r);
			return (-1);
		}
		len = NgRecvMsg(csock, r, bufsiz, NULL);
		if (len < 0) {
			warn("recv msg");
			free(r);
			return (-1);
		}
		if ((size_t)len < sizeof(*r)) {
			warnx("short response from netgraph");
			free(r);
			return (-1);
		}
		if (r->header.arglen + sizeof(*r) <= bufsiz) {
			*resp = r;
			*rlen = len;
			return (0);
		}
		bufsiz = r->header.arglen + sizeof(*r);
		free(r);
	}
}

/*
 * Fetch the list of all nodes using NGM_LISTNODES.
 */
static int
fetch_nodes(void)
{
	struct ng_mesg *resp = NULL;
	struct namelist *nlist;
	size_t rlen;
	u_int32_t k;

	if (send_recv_msg(".", NGM_LISTNODES, &resp, &rlen) < 0)
		return (CMDRTN_ERROR);

	nlist = (struct namelist *)resp->data;
	for (k = 0; k < nlist->numnames; k++) {
		if (add_node(&nlist->nodeinfo[k]) == NULL) {
			free(resp);
			return (CMDRTN_ERROR);
		}
	}
	free(resp);
	return (CMDRTN_OK);
}

/*
 * Fetch hook information for one node and create edges.
 */
static int
fetch_hooks_for_node(ng_ID_t id, u_int32_t hooks)
{
	char path[NG_PATHSIZ];
	struct ng_mesg *resp = NULL;
	struct hooklist *hlist;
	size_t rlen;
	u_int32_t k;

	(void)hooks;
	snprintf(path, sizeof(path), "[%lx]:", (u_long)id);

	if (send_recv_msg(path, NGM_LISTHOOKS, &resp, &rlen) < 0)
		return (CMDRTN_ERROR);

	hlist = (struct hooklist *)resp->data;
	for (k = 0; k < hlist->nodeinfo.hooks; k++) {
		struct linkinfo *link = &hlist->link[k];
		struct nodeinfo *peer = &link->nodeinfo;

		if (add_node(peer) == NULL) {
			free(resp);
			return (CMDRTN_ERROR);
		}
		if (add_edge(id, peer->id, link->ourhook, link->peerhook) < 0) {
			free(resp);
			return (CMDRTN_ERROR);
		}
	}
	free(resp);
	return (CMDRTN_OK);
}

/*
 * Fetch hooks for all known nodes.  New peers discovered during the loop
 * are also processed, although NGM_LISTNODES is expected to list all nodes.
 */
static int
fetch_hooks(void)
{
	int i;

	i = 0;
	while (i < num_nodes) {
		if (fetch_hooks_for_node(nodes[i].info.id,
		    nodes[i].info.hooks) != CMDRTN_OK)
			return (CMDRTN_ERROR);
		i++;
	}
	return (CMDRTN_OK);
}

/*
 * Adjacency helpers.
 */
static const char *
edge_hook_at(int node_idx, int edge_idx)
{
	struct gedge *e = &edges[edge_idx];

	if (nodes[node_idx].info.id == e->id1)
		return (e->hook1);
	return (e->hook2);
}

static int	 adj_sort_node_idx;

static int
adj_cmp(const void *a, const void *b)
{
	const int ea = *(const int *)a;
	const int eb = *(const int *)b;
	const char *ha = edge_hook_at(adj_sort_node_idx, ea);
	const char *hb = edge_hook_at(adj_sort_node_idx, eb);
	ng_ID_t na, nb;
	int c;

	c = strcmp(ha, hb);
	if (c != 0)
		return (c);

	na = (nodes[adj_sort_node_idx].info.id == edges[ea].id1) ?
	    edges[ea].id2 : edges[ea].id1;
	nb = (nodes[adj_sort_node_idx].info.id == edges[eb].id1) ?
	    edges[eb].id2 : edges[eb].id1;
	if (na < nb)
		return (-1);
	if (na > nb)
		return (1);
	return (0);
}

static void
add_adj(struct gnode *gn, int edge_idx)
{
	if (gn->nadj >= gn->cap_adj) {
		int newcap = gn->cap_adj == 0 ? 4 : gn->cap_adj * 2;
		int *newadj = realloc(gn->adj, newcap * sizeof(*newadj));
		if (newadj == NULL) {
			warn("realloc");
			return;
		}
		gn->adj = newadj;
		gn->cap_adj = newcap;
	}
	gn->adj[gn->nadj++] = edge_idx;
}

static void
add_child(int parent_idx, int child_idx)
{
	struct gnode *gn = &nodes[parent_idx];

	if (gn->nchildren >= gn->cap_children) {
		int newcap = gn->cap_children == 0 ? 4 : gn->cap_children * 2;
		int *newc = realloc(gn->children, newcap * sizeof(*newc));
		if (newc == NULL) {
			warn("realloc");
			return;
		}
		gn->children = newc;
		gn->cap_children = newcap;
	}
	gn->children[gn->nchildren++] = child_idx;
}

static void
build_adjacency(void)
{
	int i;

	for (i = 0; i < num_edges; i++) {
		struct gnode *n1 = find_node(edges[i].id1);
		struct gnode *n2 = find_node(edges[i].id2);

		if (n1 != NULL && n2 != NULL) {
			add_adj(n1, i);
			add_adj(n2, i);
		}
	}
}

static void
sort_adjacency(void)
{
	int i;

	for (i = 0; i < num_nodes; i++) {
		adj_sort_node_idx = i;
		qsort(nodes[i].adj, nodes[i].nadj, sizeof(int), adj_cmp);
	}
}

/*
 * Build a DFS spanning tree starting at root.  Nodes are already sorted
 * by id, so choosing the first unvisited node gives a deterministic root.
 */
static void
build_tree(int u, int comp_id)
{
	int i;

	nodes[u].visited = 1;
	nodes[u].comp = comp_id;

	for (i = 0; i < nodes[u].nadj; i++) {
		struct gedge *e = &edges[nodes[u].adj[i]];
		struct gnode *vgn;
		int v;
		const char *hook_u, *hook_v;

		if (nodes[u].info.id == e->id1) {
			vgn = find_node(e->id2);
			hook_u = e->hook1;
			hook_v = e->hook2;
		} else {
			vgn = find_node(e->id1);
			hook_u = e->hook2;
			hook_v = e->hook1;
		}
		if (vgn == NULL)
			continue;
		v = (int)(vgn - nodes);

		if (nodes[v].visited) {
			if (v != nodes[u].parent)
				e->tree = 0;
			continue;
		}

		e->tree = 1;
		e->parent = u;
		e->child = v;
		strlcpy(e->hook_parent, hook_u, sizeof(e->hook_parent));
		strlcpy(e->hook_child, hook_v, sizeof(e->hook_child));

		/*
		 * If this edge is parallel to a previously added tree edge,
		 * make this one non-tree to keep the tree a simple graph.
		 */
		if (nodes[v].parent != -1)
			e->tree = 0;
		else
			nodes[v].parent = u;
		if (e->tree) {
			add_child(u, v);
			build_tree(v, comp_id);
		}
	}
}

/*
 * Compute the required width of each subtree (post-order).
 */
static int
compute_subtree_width(int u)
{
	struct gnode *gn = &nodes[u];
	int sum, i;

	if (gn->nchildren == 0) {
		gn->subtree_w = box_width;
		return (box_width);
	}

	sum = 0;
	for (i = 0; i < gn->nchildren; i++)
		sum += compute_subtree_width(gn->children[i]);
	sum += (gn->nchildren - 1) * CHILD_GAP;

	gn->subtree_w = (box_width > sum) ? box_width : sum;
	return (gn->subtree_w);
}

/*
 * Place a node and recurse into its children.
 */
static void
place_node(int u, int cx, int y, int level)
{
	struct gnode *gn = &nodes[u];
	int total, start, child_y, i;

	gn->cx = cx;
	gn->y = y;
	gn->level = level;
	gn->left = cx - box_width / 2;
	gn->right = cx + box_width / 2;

	if (gn->nchildren == 0)
		return;

	total = 0;
	for (i = 0; i < gn->nchildren; i++)
		total += nodes[gn->children[i]].subtree_w;
	total += (gn->nchildren - 1) * CHILD_GAP;

	start = cx - total / 2;
	child_y = y + BOX_H + GAP;
	for (i = 0; i < gn->nchildren; i++) {
		int ci = gn->children[i];
		int ccx = start + nodes[ci].subtree_w / 2;

		place_node(ci, ccx, child_y, level + 1);
		start += nodes[ci].subtree_w + CHILD_GAP;
	}
}

/*
 * Shift every node in a component horizontally by offset columns.
 */
static void
shift_component(int comp_id, int offset)
{
	int i;

	for (i = 0; i < num_nodes; i++) {
		if (nodes[i].comp != comp_id)
			continue;
		nodes[i].cx += offset;
		nodes[i].left += offset;
		nodes[i].right += offset;
	}
}

/*
 * Compute the common node box width from the longest name/type string.
 */
static void
compute_layout(void)
{
	size_t max_len = 0;
	const char *name, *type;
	int i;

	for (i = 0; i < num_nodes; i++) {
		name = nodes[i].info.name[0] ? nodes[i].info.name : UNNAMED;
		type = nodes[i].info.type[0] ? nodes[i].info.type : UNNAMED;
		max_len = MAX(max_len, strlen(name));
		max_len = MAX(max_len, strlen(type));
	}

	box_inner_w = (int)max_len + 4;
	if (box_inner_w < 9)
		box_inner_w = 9;
	box_width = box_inner_w + 2;
	if ((box_width % 2) == 0)
		box_width++;
}

/*
 * Build the tree layout for all components.
 */
static void
layout_graph(void)
{
	int i;

	build_adjacency();
	sort_adjacency();

	comp_count = 0;
	next_comp_x = HMARGIN;
	for (i = 0; i < num_nodes; i++) {
		int min_left, max_right, max_y, offset, j;

		if (nodes[i].visited)
			continue;

		build_tree(i, comp_count);
		compute_subtree_width(i);
		place_node(i, 0, 0, 0);

		min_left = INT_MAX;
		max_right = INT_MIN;
		max_y = INT_MIN;
		for (j = 0; j < num_nodes; j++) {
			if (nodes[j].comp != comp_count)
				continue;
			if (nodes[j].left < min_left)
				min_left = nodes[j].left;
			if (nodes[j].right > max_right)
				max_right = nodes[j].right;
			if (nodes[j].y > max_y)
				max_y = nodes[j].y;
		}

		offset = next_comp_x - min_left;
		shift_component(comp_count, offset);
		next_comp_x += (max_right - min_left + 1) + COMP_GAP;
		comp_count++;
	}
}

static void
find_bounds(int *min_left, int *max_right, int *max_y)
{
	int i;

	*min_left = INT_MAX;
	*max_right = INT_MIN;
	*max_y = INT_MIN;
	for (i = 0; i < num_nodes; i++) {
		if (nodes[i].left < *min_left)
			*min_left = nodes[i].left;
		if (nodes[i].right > *max_right)
			*max_right = nodes[i].right;
		if (nodes[i].y > *max_y)
			*max_y = nodes[i].y;
	}
}

/*
 * Canvas helpers.
 */
static void
free_canvas(void)
{
	int i;

	if (canvas == NULL)
		return;
	for (i = 0; i < canvas_rows; i++)
		free(canvas[i]);
	free(canvas);
	canvas = NULL;
	canvas_rows = 0;
	canvas_cols = 0;
}

static int
init_canvas(int rows, int cols)
{
	int i, j;

	free_canvas();
	canvas = malloc(rows * sizeof(char *));
	if (canvas == NULL) {
		warn("malloc");
		return (-1);
	}
	for (i = 0; i < rows; i++) {
		canvas[i] = malloc(cols + 1);
		if (canvas[i] == NULL) {
			warn("malloc");
			while (--i >= 0)
				free(canvas[i]);
			free(canvas);
			canvas = NULL;
			return (-1);
		}
		for (j = 0; j < cols; j++)
			canvas[i][j] = ' ';
		canvas[i][cols] = '\0';
	}
	canvas_rows = rows;
	canvas_cols = cols;
	return (0);
}

static void
putch(int r, int c, char ch)
{
	char cur;

	if (r < 0 || r >= canvas_rows || c < 0 || c >= canvas_cols)
		return;
	cur = canvas[r][c];
	if (ch == cur)
		return;
	if (cur == ' ') {
		canvas[r][c] = ch;
		return;
	}
	if (ch == '+' || cur == '+') {
		canvas[r][c] = '+';
		return;
	}
	if ((ch == '|' && cur == '-') || (ch == '-' && cur == '|'))
		canvas[r][c] = '+';
}

static void
putstr(int r, int c, const char *s)
{
	int i;

	if (r < 0 || r >= canvas_rows)
		return;
	for (i = 0; s[i] != '\0'; i++) {
		if (c + i < 0 || c + i >= canvas_cols)
			continue;
		if (canvas[r][c + i] == ' ')
			canvas[r][c + i] = s[i];
	}
}

static void
putstr_centered(int r, int c, const char *text)
{
	const char *s = text[0] ? text : UNNAMED;
	int len = strlen(s);
	int start = c - len / 2;

	putstr(r, start, s);
}

static void
draw_box(int idx)
{
	struct gnode *gn = &nodes[idx];
	int r = gn->y;
	int l = gn->left;
	int rt = gn->right;
	int c = gn->cx;
	int j;

	for (j = l; j <= rt; j++)
		putch(r, j, '-');
	putch(r, l, '+');
	putch(r, rt, '+');

	putch(r + 1, l, '|');
	putch(r + 1, rt, '|');
	putstr_centered(r + 1, c, gn->info.name);

	putch(r + 2, l, '|');
	putch(r + 2, rt, '|');
	putstr_centered(r + 2, c, gn->info.type);

	for (j = l; j <= rt; j++)
		putch(r + 3, j, '-');
	putch(r + 3, l, '+');
	putch(r + 3, rt, '+');
}

/*
 * Draw a tree edge as a straight vertical line from parent to child,
 * with source and target hook labels in the rows adjacent to each box.
 */
static void
draw_tree_edge(int eidx)
{
	struct gedge *e = &edges[eidx];
	struct gnode *p = &nodes[e->parent];
	struct gnode *c = &nodes[e->child];
	int col = c->cx;
	int sr = p->y + BOX_H;
	int er = c->y - 1;
	int r;

	putstr(sr, col - strlen(e->hook_parent) / 2, e->hook_parent);
	putstr(er, col - strlen(e->hook_child) / 2, e->hook_child);

	putch(p->y + BOX_H - 1, col, '+');
	putch(c->y, col, '+');

	for (r = sr + 1; r < er; r++)
		putch(r, col, '|');
}

/*
 * Find an empty attachment cell just below the source box.  The whole
 * hook label must fit in empty cells, otherwise it would overwrite an
 * existing tree label.
 */
static int
find_source_attach(int src, int tgt_cx, const char *label,
    int *sr, int *sc)
{
	struct gnode *gn = &nodes[src];
	int lablen = strlen(label);
	int best_c = -1, best_dist = INT_MAX;
	int r, c;

	for (r = gn->y + BOX_H;
	    r < gn->y + BOX_H + CROSS_VOFFSET && r < canvas_rows; r++) {
		for (c = gn->left + 1; c < gn->right; c++) {
			int start = c - lablen / 2;
			int end = start + lablen - 1;
			int k, ok = 1;

			if (start < 0 || end >= canvas_cols)
				continue;
			for (k = start; k <= end; k++) {
				if (canvas[r][k] != ' ') {
					ok = 0;
					break;
				}
			}
			if (!ok)
				continue;
			if (abs(c - tgt_cx) < best_dist) {
				best_dist = abs(c - tgt_cx);
				best_c = c;
			}
		}
		if (best_c >= 0)
			break;
	}
	if (best_c < 0)
		return (-1);
	*sr = r;
	*sc = best_c;
	return (0);
}

/*
 * Find an empty attachment cell just outside the target box (left or
 * right wall).  The hook label is placed completely outside the box.
 * Return the wall column in *wall_col.
 */
static int
find_target_attach(int tgt, int src_cx, const char *label,
    int *tr, int *tc, int *wall_col)
{
	struct gnode *gn = &nodes[tgt];
	int lablen = strlen(label);
	int side = (gn->cx < src_cx) ? -1 : 1;
	int s, i;

	for (s = 0; s < 2; s++) {
		int w = (side < 0) ? gn->left : gn->right;
		int rows[2] = { gn->y + 1, gn->y + 2 };

		for (i = 0; i < 2; i++) {
			int r = rows[i];
			int c = w + side * (4 + lablen / 2);
			int start = c - lablen / 2;
			int end = start + lablen - 1;
			int k, ok = 1;
			int stub;

			if (r < 0 || r >= canvas_rows)
				continue;
			if (start < 0 || end >= canvas_cols)
				continue;
			for (k = start; k <= end; k++) {
				if (canvas[r][k] != ' ') {
					ok = 0;
					break;
				}
			}
			if (!ok)
				continue;
			stub = w + side;
			if (stub < 0 || stub >= canvas_cols ||
			    canvas[r][stub] != ' ')
				continue;

			*tr = r;
			*tc = c;
			*wall_col = w;
			return (0);
		}
		side = -side;
	}

	/*
	 * Fallback: try to place the target label on the side of the box
	 * that faces away from the source, but at a column far enough from
	 * the box that the label plus a small stub fit.
	 */
	{
		int w = (gn->cx < src_cx) ? gn->left : gn->right;
		int side2 = (gn->cx < src_cx) ? -1 : 1;
		int c = w + side2 * (4 + lablen / 2);
		int start = c - lablen / 2;
		int end = start + lablen - 1;
		int r;

		for (r = gn->y + 1; r < gn->y + BOX_H - 1; r++) {
			int k, ok = 1;
			int stub;

			if (r < 0 || r >= canvas_rows)
				continue;
			if (start < 0 || end >= canvas_cols)
				continue;
			for (k = start; k <= end; k++) {
				if (canvas[r][k] != ' ') {
					ok = 0;
					break;
				}
			}
			if (!ok)
				continue;
			stub = w + side2;
			if (stub < 0 || stub >= canvas_cols ||
			    canvas[r][stub] != ' ')
				continue;
			*tr = r;
			*tc = c;
			*wall_col = w;
			return (0);
		}
	}
	return (-1);
}

/*
 * BFS route finding on the canvas.  Empty cells are passable; occupied
 * cells (boxes, labels, lines) are blocked.  Returns an array of encoded
 * positions and its length in *pathlen.
 */
static int
bfs_route(int sr, int sc, int er, int ec, int **path, int *pathlen)
{
	int ncells = canvas_rows * canvas_cols;
	int *q, *prev;
	int qh = 0, qt = 0;
	int start, end, cur, len, i;
	const int dr[4] = { -1, 1, 0, 0 };
	const int dc[4] = { 0, 0, -1, 1 };

	*path = NULL;
	*pathlen = 0;

	q = malloc(ncells * sizeof(int));
	prev = malloc(ncells * sizeof(int));
	if (q == NULL || prev == NULL) {
		warn("malloc");
		free(q);
		free(prev);
		return (-1);
	}
	for (i = 0; i < ncells; i++)
		prev[i] = -1;

	start = sr * canvas_cols + sc;
	end = er * canvas_cols + ec;
	q[qt++] = start;
	prev[start] = start;

	while (qh < qt) {
		int r, c, d;

		cur = q[qh++];
		if (cur == end)
			break;
		r = cur / canvas_cols;
		c = cur % canvas_cols;
		for (d = 0; d < 4; d++) {
			int nr = r + dr[d];
			int nc = c + dc[d];
			int nidx;

			if (nr < 0 || nr >= canvas_rows ||
			    nc < 0 || nc >= canvas_cols)
				continue;
			nidx = nr * canvas_cols + nc;
			if (prev[nidx] != -1)
				continue;
			if (canvas[nr][nc] != ' ')
				continue;
			prev[nidx] = cur;
			q[qt++] = nidx;
		}
	}

	if (prev[end] == -1) {
		free(q);
		free(prev);
		return (-1);
	}

	len = 0;
	for (cur = end; ; cur = prev[cur]) {
		len++;
		if (cur == start)
			break;
	}

	*path = malloc(len * sizeof(int));
	if (*path == NULL) {
		warn("malloc");
		free(q);
		free(prev);
		return (-1);
	}
	*pathlen = len;
	cur = end;
	for (i = len - 1; i >= 0; i--) {
		(*path)[i] = cur;
		if (cur == start)
			break;
		cur = prev[cur];
	}

	free(q);
	free(prev);
	return (0);
}

/*
 * Return true if (r,c) is a box corner: a '+' with a horizontal edge on
 * one side and a vertical edge on the other.
 */
static int
is_box_corner(int r, int c)
{
	int has_h = 0, has_v = 0;

	if (canvas[r][c] != '+')
		return (0);
	if (c > 0 && canvas[r][c - 1] == '-')
		has_h = 1;
	if (c < canvas_cols - 1 && canvas[r][c + 1] == '-')
		has_h = 1;
	if (r > 0 && canvas[r - 1][c] == '|')
		has_v = 1;
	if (r < canvas_rows - 1 && canvas[r + 1][c] == '|')
		has_v = 1;
	return (has_h && has_v);
}

/*
 * Draw the line portion of a path, leaving the endpoints for labels.
 */
static void
draw_path_line(int *path, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		int r = path[i] / canvas_cols;
		int c = path[i] % canvas_cols;
		int pr = 0, pc = 0, nr = 0, nc = 0;
		char ch;

		if (i == 0 || i == len - 1)
			continue;

		if (canvas[r][c] != ' ')
			continue;

		ch = '+';
		if (i > 0 && i < len - 1) {
			pr = path[i - 1] / canvas_cols;
			pc = path[i - 1] % canvas_cols;
			nr = path[i + 1] / canvas_cols;
			nc = path[i + 1] % canvas_cols;

			if (pr == nr)
				ch = '-';
			else if (pc == nc)
				ch = '|';
		}

		/*
		 * Avoid drawing a '+' immediately beside a box corner; it makes
		 * the corner look doubled.  Use the straight segment instead.
		 */
		if (ch == '+') {
			int corner_near = 0;

			if (r > 0 && is_box_corner(r - 1, c))
				corner_near = 1;
			if (r < canvas_rows - 1 && is_box_corner(r + 1, c))
				corner_near = 1;
			if (c > 0 && is_box_corner(r, c - 1))
				corner_near = 1;
			if (c < canvas_cols - 1 && is_box_corner(r, c + 1))
				corner_near = 1;
			if (corner_near) {
				if (pr == nr)
					ch = '-';
				else if (pc == nc)
					ch = '|';
			}
		}

		putch(r, c, ch);
	}
}

/*
 * Draw a non-tree (cross/back) edge by routing around obstacles.
 */
static void
route_cross_edge(int eidx)
{
	struct gedge *e = &edges[eidx];
	struct gnode *srcgn = find_node(e->id1);
	struct gnode *tgtgn = find_node(e->id2);
	int src, tgt;
	int sr, sc, tr, tc, wall_col;
	int *path = NULL;
	int pathlen = 0;

	if (srcgn == NULL || tgtgn == NULL)
		return;
	src = (int)(srcgn - nodes);
	tgt = (int)(tgtgn - nodes);

	if (find_source_attach(src, tgtgn->cx, e->hook1, &sr, &sc) < 0)
		return;
	if (find_target_attach(tgt, srcgn->cx, e->hook2, &tr, &tc, &wall_col) < 0)
		return;

	if (bfs_route(sr, sc, tr, tc, &path, &pathlen) < 0)
		goto out;

	putstr(sr, sc - strlen(e->hook1) / 2, e->hook1);
	putstr(tr, tc - strlen(e->hook2) / 2, e->hook2);

	putch(srcgn->y + BOX_H - 1, sc, '+');

	/*
	 * Place a '+' at the target wall only when the label is outside the
	 * box.  For cycle edges the label may sit on the inside of the wall;
	 * in that case draw a horizontal connector through the wall, then
	 * extend the stub from the opposite wall to the label.
	 */
	if ((wall_col == tgtgn->left && tc < wall_col) ||
	    (wall_col == tgtgn->right && tc > wall_col)) {
		/*
		 * Label outside the wall.  The horizontal connector from the wall
		 * to the label is drawn by draw_path_line() along the BFS path.
		 */
	} else {
		/* Label inside the wall: pierce through to the opposite wall. */
		int opp = (wall_col == tgtgn->left) ? tgtgn->right : tgtgn->left;
		int step = (opp < tc) ? 1 : -1;
		int cc;

		putch(tr, wall_col, '-');
		putch(tr, opp, '+');
		for (cc = opp + step; cc != tc; cc += step)
			putch(tr, cc, '-');
	}

	draw_path_line(path, pathlen);

out:
	free(path);
}

/*
 * Draw all edges, tree edges first and non-tree edges afterwards.
 */
static void
draw_edges(void)
{
	int i;

	for (i = 0; i < num_edges; i++)
		if (edges[i].tree)
			draw_tree_edge(i);
	for (i = 0; i < num_edges; i++)
		if (!edges[i].tree)
			route_cross_edge(i);
}

/*
 * Render the graph into the canvas and print it.
 */
static void
print_canvas_from(int start_row)
{
	int i, j;
	int last_real = canvas_rows - 1;

	/* Trim trailing blank rows too. */
	while (last_real >= start_row) {
		int blank = 1;

		for (j = 0; j < canvas_cols; j++) {
			if (canvas[last_real][j] != ' ') {
				blank = 0;
				break;
			}
		}
		if (!blank)
			break;
		last_real--;
	}

	for (i = start_row; i <= last_real; i++) {
		/*
		 * Print every row as-is, but stop at the last non-space
		 * character to avoid trailing blanks.
		 */
		int last = canvas_cols - 1;

		while (last >= 0 && canvas[i][last] == ' ')
			last--;
		if (last < 0) {
			putchar('\n');
			continue;
		}
		for (j = 0; j <= last; j++)
			putchar(canvas[i][j]);
		putchar('\n');
	}
}

static void
render_graph(void)
{
	int min_left, max_right, max_y, rows, cols, i, top;

	compute_layout();
	layout_graph();

	find_bounds(&min_left, &max_right, &max_y);

	rows = max_y + BOX_H + VMARGIN;
	cols = max_right + HMARGIN + 1;
	if (cols < next_comp_x + HMARGIN)
		cols = next_comp_x + HMARGIN;
	if (rows < VMARGIN + BOX_H)
		rows = VMARGIN + BOX_H;

	/*
	 * Account for the horizontal space needed by target hook labels that
	 * may be placed to the right of the rightmost box.
	 */
	{
		int i;

		for (i = 0; i < num_edges; i++) {
			struct gedge *e = &edges[i];
			struct gnode *tgtgn;
			int need;

			if (e->tree)
				continue;
			if (e->hook2[0] == '\0')
				continue;
			tgtgn = find_node(e->id2);
			if (tgtgn == NULL)
				continue;
			need = tgtgn->right + 4 + strlen(e->hook2) +
			    HMARGIN + 1;
			if (need > cols)
				cols = need;
		}
	}

	if (init_canvas(rows, cols) < 0)
		return;

	for (i = 0; i < num_nodes; i++)
		draw_box(i);

	draw_edges();

	/* Trim leading blank rows. */
	for (top = 0; top < canvas_rows; top++) {
		int j;

		for (j = 0; j < canvas_cols; j++)
			if (canvas[top][j] != ' ')
				break;
		if (j < canvas_cols)
			break;
	}
	print_canvas_from(top);
	free_canvas();
}

/*
 * Main entry point for the graph command.
 */
static int
GraphCmd(int ac, const char **av)
{
	(void)ac;
	(void)av;

	if (fetch_nodes() != CMDRTN_OK)
		return (CMDRTN_ERROR);
	if (fetch_hooks() != CMDRTN_OK)
		return (CMDRTN_ERROR);

	qsort(nodes, num_nodes, sizeof(*nodes), node_compare);

	if (num_nodes == 0) {
		printf("No nodes.\n");
		return (CMDRTN_OK);
	}

	render_graph();

	free_graph();
	return (CMDRTN_OK);
}

