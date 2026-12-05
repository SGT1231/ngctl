/*
 * graph.c
 *
 * Copyright (c) 2026 SGT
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

#ifdef TEST_GRAPH
#include <ngctl.h>
#else
#include "ngctl.h"
#endif

#define UNNAMED		"<unnamed>"

/* Layout constants */
#define BOX_H		4	/* node box height in rows */
#define GAP		5	/* rows between a parent bottom and child top */
#define CHILD_GAP	6	/* min columns between child subtrees */
#define H_GAP		6	/* min columns between parent and right child */
#define HMARGIN		4	/* canvas horizontal margin */
#define VMARGIN		4	/* canvas vertical margin */
#define COMP_GAP	8	/* columns between disconnected components */
#define CROSS_VOFFSET	2	/* rows from source box for cross edges */
#define MAX_PATH	256	/* longest simple path search limit */

/*
 * Internal graph structures.
 *
 * Layout policy:
 *  - The longest simple path from a component's start node is the main
 *    path and is laid out vertically.
 *  - Nodes not on the main path are attached as side branches to the
 *    closest main-path node and laid out to the right (and downwards if
 *    they have further descendants).
 */
struct gnode {
	struct nodeinfo	 info;
	int		 comp;		/* component id */
	int		 placed;	/* already laid out */
	int		 on_main;	/* member of main path */
	int		 main_order;	/* index on main path */
	int		 cx;		/* box center column */
	int		 cy;		/* box center row */
	int		 x;		/* left column (kept in sync with cx) */
	int		 y;		/* top row */
	int		 left;		/* left column */
	int		 right;		/* right column */
	int		 top;		/* top row */
	int		 bottom;	/* bottom row */
	int		 subtree_w;	/* width of this node plus branches */
	int		 subtree_h;	/* height of this node plus branches */
	int		*branches;	/* descendants laid out below */
	int		 nbranches;
	int		 cap_branches;
	int		*side;		/* side branches to the right */
	int		 nside;
	int		 cap_side;
	int		*adj;		/* adjacent edge indices */
	int		 nadj;
	int		 cap_adj;
	int		 src_label_y;	/* next row for source-side hook labels */
	int		 tgt_label_y;	/* next row for target-side hook labels */
};

struct gedge {
	ng_ID_t		 id1;		/* origin node id */
	ng_ID_t		 id2;		/* peer node id */
	char		 hook1[NG_HOOKSIZ];
	char		 hook2[NG_HOOKSIZ];
	int		 drawn;		/* 1 if already rendered as main/side */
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
	gn->comp = -1;
	gn->main_order = -1;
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
			free(nodes[i].branches);
			free(nodes[i].side);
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

/*
 * Convert a node id to its index in the global nodes array.
 */
static int
node_idx_by_id(ng_ID_t id)
{
	int i;

	for (i = 0; i < num_nodes; i++)
		if (nodes[i].info.id == id)
			return (i);
	return (-1);
}

/*
 * Given a node index and an adjacent edge index, return the index of the
 * peer node connected by that edge.
 */
static int
edge_peer(int node_idx, int edge_idx)
{
	struct gedge *e = &edges[edge_idx];

	if (nodes[node_idx].info.id == e->id1)
		return (node_idx_by_id(e->id2));
	return (node_idx_by_id(e->id1));
}

/*
 * Mark all nodes reachable from start with the given component id.
 * Uses a simple queue-based BFS over the undirected adjacency lists.
 */
static void
mark_component(int start, int comp_id)
{
	int *q, qh, qt, i;

	q = malloc(num_nodes * sizeof(*q));
	if (q == NULL) {
		warn("malloc");
		return;
	}
	qh = 0;
	qt = 0;
	q[qt++] = start;
	nodes[start].comp = comp_id;
	nodes[start].placed = 1;

	while (qh < qt) {
		int u = q[qh++];

		for (i = 0; i < nodes[u].nadj; i++) {
			int v = edge_peer(u, nodes[u].adj[i]);

			if (v < 0 || nodes[v].placed)
				continue;
			nodes[v].comp = comp_id;
			nodes[v].placed = 1;
			q[qt++] = v;
		}
	}
	free(q);

	/* Clear the temporary BFS marker so layout can reuse placed. */
	for (i = 0; i < num_nodes; i++)
		if (nodes[i].comp == comp_id)
			nodes[i].placed = 0;
}

/*
 * Choose the main-path start node for a component.
 * Prefer the socket-typed node with the smallest id; otherwise use the
 * node with the smallest id.
 */
static int
find_component_start(int comp_id)
{
	int best = -1;
	int i;

	for (i = 0; i < num_nodes; i++) {
		if (nodes[i].comp != comp_id)
			continue;
		if (best == -1) {
			best = i;
			continue;
		}
		if (strcmp(nodes[i].info.type, "socket") == 0) {
			if (strcmp(nodes[best].info.type, "socket") != 0 ||
			    nodes[i].info.id < nodes[best].info.id)
				best = i;
		} else if (strcmp(nodes[best].info.type, "socket") != 0 &&
		    nodes[i].info.id < nodes[best].info.id) {
			best = i;
		}
	}
	return (best);
}

/*
 * Recursive DFS to enumerate simple paths and keep the longest one.
 * Ties are broken by the terminal node id (smaller wins).
 */
static void
dfs_longest(int u, int depth, int *path, int *in_path,
    int *best_len, int *best_path)
{
	int i;

	path[depth] = u;
	if (depth + 1 > *best_len ||
	    (depth + 1 == *best_len &&
	     nodes[path[depth]].info.id < nodes[best_path[*best_len - 1]].info.id)) {
		*best_len = depth + 1;
		memcpy(best_path, path, *best_len * sizeof(*best_path));
	}

	for (i = 0; i < nodes[u].nadj; i++) {
		int v = edge_peer(u, nodes[u].adj[i]);

		if (v < 0 || in_path[v])
			continue;
		in_path[v] = 1;
		dfs_longest(v, depth + 1, path, in_path, best_len, best_path);
		in_path[v] = 0;
	}
}

/*
 * Find the longest simple path starting at start.  Returns 0 on success
 * and fills out_path/out_len.
 */
static int
find_longest_path(int start, int *out_path, int *out_len)
{
	int *path, *best_path, *in_path;
	int best_len = 0;

	path = malloc(num_nodes * sizeof(*path));
	best_path = malloc(num_nodes * sizeof(*best_path));
	in_path = calloc(num_nodes, sizeof(*in_path));
	if (path == NULL || best_path == NULL || in_path == NULL) {
		warn("malloc");
		free(path);
		free(best_path);
		free(in_path);
		return (-1);
	}

	in_path[start] = 1;
	dfs_longest(start, 0, path, in_path, &best_len, best_path);

	memcpy(out_path, best_path, best_len * sizeof(*out_path));
	*out_len = best_len;

	free(path);
	free(best_path);
	free(in_path);
	return (0);
}

/*
 * Compute the common node box width from the longest name/type string.
 */
static void
compute_box_width(void)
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
 * Place the main-path nodes in a vertical column.
 */
static void
place_main_path(int *path, int len, int main_col, int start_y)
{
	int i;

	for (i = 0; i < len; i++) {
		struct gnode *gn = &nodes[path[i]];

		gn->cx = main_col;
		gn->cy = start_y + i * (BOX_H + GAP) + BOX_H / 2;
		gn->x = gn->cx - box_width / 2;
		gn->y = start_y + i * (BOX_H + GAP);
		gn->left = gn->x;
		gn->right = gn->x + box_width;
		gn->top = gn->y;
		gn->bottom = gn->y + BOX_H;
		gn->placed = 1;
		gn->on_main = 1;
		gn->main_order = i;
	}
}

/*
 * Recursively place a subtree rooted at root.  The first unplaced
 * neighbour is placed below as a vertical continuation; any remaining
 * neighbours are placed to the right as side branches.
 */
static void
place_subtree(int root, int cx, int cy)
{
	struct gnode *gn = &nodes[root];
	int *unplaced = NULL;
	int n = 0, cap = 0;
	int side_x, i;

	gn->cx = cx;
	gn->cy = cy + BOX_H / 2;
	gn->x = cx - box_width / 2;
	gn->y = cy;
	gn->left = gn->x;
	gn->right = gn->x + box_width;
	gn->top = cy;
	gn->bottom = cy + BOX_H;
	gn->placed = 1;

	for (i = 0; i < gn->nadj; i++) {
		int v = edge_peer(root, gn->adj[i]);

		if (v < 0 || nodes[v].placed)
			continue;
		if (n >= cap) {
			cap = cap == 0 ? 4 : cap * 2;
			unplaced = realloc(unplaced, cap * sizeof(*unplaced));
			if (unplaced == NULL) {
				warn("realloc");
				return;
			}
		}
		unplaced[n++] = v;
	}

	if (n == 0) {
		free(unplaced);
		return;
	}

	/* First unplaced neighbour continues below. */
	gn->branches = realloc(gn->branches,
	    (gn->nbranches + 1) * sizeof(*gn->branches));
	gn->branches[gn->nbranches++] = unplaced[0];
	place_subtree(unplaced[0], cx, cy + BOX_H + GAP);

	/* Remaining neighbours branch to the right. */
	side_x = cx + box_width + H_GAP + box_width / 2;
	for (i = 1; i < n; i++) {
		gn->side = realloc(gn->side,
		    (gn->nside + 1) * sizeof(*gn->side));
		gn->side[gn->nside++] = unplaced[i];
		place_subtree(unplaced[i], side_x, cy);
		side_x += box_width + CHILD_GAP;
	}

	free(unplaced);
}

/*
 * Attach side branches to each main-path node.  Neighbours that are not
 * part of the main path are placed to the right of their connecting node.
 */
static void
place_main_branches(int comp_id, int main_col)
{
	int i, j;

	for (i = 0; i < num_nodes; i++) {
		struct gnode *gn = &nodes[i];
		int *unplaced = NULL;
		int n = 0, cap = 0;
		int side_x;

		if (!gn->on_main || gn->comp != comp_id)
			continue;

		for (j = 0; j < gn->nadj; j++) {
			int v = edge_peer(i, gn->adj[j]);

			if (v < 0 || nodes[v].placed)
				continue;
			if (n >= cap) {
				cap = cap == 0 ? 4 : cap * 2;
				unplaced = realloc(unplaced,
				    cap * sizeof(*unplaced));
				if (unplaced == NULL) {
					warn("realloc");
					return;
				}
			}
			unplaced[n++] = v;
		}

		if (n == 0)
			continue;

		side_x = main_col + box_width + H_GAP + box_width / 2;
		for (j = 0; j < n; j++) {
			gn->side = realloc(gn->side,
			    (gn->nside + 1) * sizeof(*gn->side));
			gn->side[gn->nside++] = unplaced[j];
			place_subtree(unplaced[j], side_x, gn->y);
			side_x += box_width + CHILD_GAP;
		}
		free(unplaced);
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
		nodes[i].x += offset;
		nodes[i].left += offset;
		nodes[i].right += offset;
	}
}

/*
 * Compute the bounding box of a component.
 */
static void
component_bounds(int comp_id, int *min_left, int *max_right, int *max_y)
{
	int i;

	*min_left = INT_MAX;
	*max_right = INT_MIN;
	*max_y = INT_MIN;
	for (i = 0; i < num_nodes; i++) {
		if (nodes[i].comp != comp_id)
			continue;
		if (nodes[i].left < *min_left)
			*min_left = nodes[i].left;
		if (nodes[i].right > *max_right)
			*max_right = nodes[i].right;
		if (nodes[i].y > *max_y)
			*max_y = nodes[i].y;
	}
}

/*
 * Layout one connected component.  The component is placed with its
 * main path vertical and side branches extending to the right.
 */
static void
layout_component(int comp_id, int *next_x, int *next_y)
{
	int start, *path, path_len;
	int min_left, max_right, max_y;
	int offset;

	start = find_component_start(comp_id);
	if (start < 0)
		return;

	path = malloc(num_nodes * sizeof(*path));
	if (path == NULL) {
		warn("malloc");
		return;
	}

	if (find_longest_path(start, path, &path_len) < 0) {
		free(path);
		return;
	}

	place_main_path(path, path_len, *next_x + box_width / 2, *next_y);
	place_main_branches(comp_id, *next_x + box_width / 2);

	component_bounds(comp_id, &min_left, &max_right, &max_y);
	offset = *next_x - min_left;
	shift_component(comp_id, offset);
	*next_x += (max_right - min_left + 1) + COMP_GAP;
	if (max_y + BOX_H > *next_y)
		*next_y = max_y + BOX_H;

	free(path);
}

/*
 * Build the graph layout for all components.
 */
static void
layout_graph(void)
{
	int i;
	int next_x, next_y;

	build_adjacency();
	comp_count = 0;

	/* Mark connected components using BFS. */
	for (i = 0; i < num_nodes; i++) {
		if (nodes[i].comp != -1)
			continue;
		mark_component(i, comp_count);
		comp_count++;
	}

	next_x = HMARGIN;
	next_y = VMARGIN;
	for (i = 0; i < comp_count; i++) {
		int min_left, max_right, max_y;
		int comp_x, comp_y;

		comp_x = next_x;
		comp_y = next_y;
		layout_component(i, &comp_x, &comp_y);

		component_bounds(i, &min_left, &max_right, &max_y);
		if (max_y + BOX_H + COMP_GAP > next_y)
			next_y = max_y + BOX_H + COMP_GAP;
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
 * Pick attachment points on the outside of the source and target boxes.
 * The chosen side faces the peer node so the BFS path starts and ends in
 * empty cells just outside the box walls.
 */
static void
get_attach(int src_idx, int tgt_idx, int *sr, int *sc, int *tr, int *tc)
{
	struct gnode *s = &nodes[src_idx];
	struct gnode *t = &nodes[tgt_idx];
	int dx = t->cx - s->cx;
	int dy = t->cy - s->cy;

	if (abs(dy) >= abs(dx)) {
		/* vertical connection */
		if (t->cy > s->cy) {
			*sr = s->bottom + 1;
			*sc = s->cx;
			*tr = t->top - 1;
			*tc = t->cx;
		} else {
			*sr = s->top - 1;
			*sc = s->cx;
			*tr = t->bottom + 1;
			*tc = t->cx;
		}
	} else {
		/* horizontal connection */
		if (t->cx > s->cx) {
			*sr = s->cy;
			*sc = s->right + 1;
			*tr = t->cy;
			*tc = t->left - 1;
		} else {
			*sr = s->cy;
			*sc = s->left - 1;
			*tr = t->cy;
			*tc = t->right + 1;
		}
	}
}

/*
 * Draw one edge by routing between the centers of its two endpoints.
 * Hook names are placed next to the corresponding endpoint.  All edges
 * are drawn individually; cycles and confluences are routed around boxes
 * and other edges by the BFS path finder.
 */
static void
route_edge(int eidx)
{
	struct gedge *e = &edges[eidx];
	struct gnode *n1 = find_node(e->id1);
	struct gnode *n2 = find_node(e->id2);
	int i1, i2;
	int sr, sc, tr, tc;
	int lr, lc;
	const char *h1, *h2;
	int *path = NULL;
	int pathlen = 0;

	if (n1 == NULL || n2 == NULL)
		return;
	i1 = (int)(n1 - nodes);
	i2 = (int)(n2 - nodes);

	/* Source is the upper/left node, target is the lower/right node. */
	if (n1->y < n2->y || (n1->y == n2->y && n1->x < n2->x)) {
		get_attach(i1, i2, &sr, &sc, &tr, &tc);
		h1 = e->hook1;
		h2 = e->hook2;
	} else {
		get_attach(i2, i1, &sr, &sc, &tr, &tc);
		h1 = e->hook2;
		h2 = e->hook1;
	}

	if (bfs_route(sr, sc, tr, tc, &path, &pathlen) < 0)
		goto out;

	draw_path_line(path, pathlen);

	/*
	 * Place hook labels on the side of the box that faces away from the
	 * edge direction.  Source labels go behind the source box; target
	 * labels go in front of the target box.  Multiple labels on the same
	 * node are stacked outward using per-node counters.
	 */
	if (abs(tr - sr) >= abs(tc - sc)) {
		/* vertical edge: source below, target above */
		lr = n1->src_label_y++;
		lc = n1->cx - (int)strlen(h1) / 2;
		putstr(lr, lc, h1);
		lr = n2->tgt_label_y--;
		lc = n2->cx - (int)strlen(h2) / 2;
		putstr(lr, lc, h2);
	} else {
		/* horizontal edge: source below (offset from vertical), target left */
		lr = n1->src_label_y + 1;
		if (lr > n1->bottom + 1)
			n1->src_label_y = lr;
		lc = n1->right + 2;
		putstr(lr, lc, h1);
		lr = n2->cy;
		lc = n2->left - (int)strlen(h2) - 1;
		putstr(lr, lc, h2);
	}

out:
	free(path);
}

/*
 * Draw all edges.
 */
static void
draw_edges(void)
{
	int i;

	for (i = 0; i < num_edges; i++)
		route_edge(i);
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

	compute_box_width();
	layout_graph();

	find_bounds(&min_left, &max_right, &max_y);

	rows = max_y + BOX_H + VMARGIN;
	cols = max_right + HMARGIN + 1;
	if (rows < VMARGIN + BOX_H)
		rows = VMARGIN + BOX_H;

	/*
	 * Account for the horizontal space needed by hook labels that may be
	 * placed outside the rightmost box.
	 */
	{
		int i;

		for (i = 0; i < num_edges; i++) {
			struct gedge *e = &edges[i];
			struct gnode *n1g = find_node(e->id1);
			struct gnode *n2g = find_node(e->id2);
			int need;

			if (n1g == NULL || n2g == NULL)
				continue;
			if (e->hook1[0] != '\0') {
				need = n1g->right + 4 + (int)strlen(e->hook1) +
				    HMARGIN + 1;
				if (need > cols)
					cols = need;
			}
			if (e->hook2[0] != '\0') {
				need = n2g->right + 4 + (int)strlen(e->hook2) +
				    HMARGIN + 1;
				if (need > cols)
					cols = need;
			}
		}
	}

	if (init_canvas(rows, cols) < 0)
		return;

	for (i = 0; i < num_nodes; i++) {
		nodes[i].src_label_y = nodes[i].bottom + 1;
		nodes[i].tgt_label_y = nodes[i].top - 1;
	}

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

