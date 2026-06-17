// SPDX-License-Identifier: LGPL-2.1+

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_tunnel.h>
#include <linux/netlink.h>
#include <linux/if.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include <netlink/cache.h>
#include <netlink/errno.h>
#include <netlink/netlink.h>
#include <netlink/socket.h>
#include <netlink/route/addr.h>
#include <netlink/route/link.h>
#include <netlink/route/link/bridge.h>
#include <netlink/route/link/ipgre.h>

#if LUA_VERSION_NUM == 501
#define lua_rawlen lua_objlen
#ifndef luaL_newlib
#define luaL_newlib(L, l) (lua_newtable((L)), luaL_register((L), NULL, (l)))
#endif
#endif

static int abs_index(lua_State *L, int idx)
{
	if (idx > 0 || idx <= LUA_REGISTRYINDEX)
		return idx;
	return lua_gettop(L) + idx + 1;
}

static int push_nl_error(lua_State *L, int err)
{
	lua_pushnil(L);
	lua_pushstring(L, nl_geterror(err));
	lua_pushinteger(L, err);
	return 3;
}

static int push_ok(lua_State *L)
{
	lua_pushboolean(L, 1);
	return 1;
}

static int open_route_socket(struct nl_sock **out)
{
	struct nl_sock *sk;
	int err;

	sk = nl_socket_alloc();
	if (!sk)
		return -NLE_NOMEM;

	err = nl_connect(sk, NETLINK_ROUTE);
	if (err < 0) {
		nl_socket_free(sk);
		return err;
	}

	*out = sk;
	return 0;
}

static int get_link_by_name(struct nl_sock *sk, const char *ifname, struct rtnl_link **out)
{
	struct nl_cache *cache = NULL;
	struct rtnl_link *link;
	int err;

	err = rtnl_link_alloc_cache(sk, AF_UNSPEC, &cache);
	if (err < 0)
		return err;

	link = rtnl_link_get_by_name(cache, ifname);
	nl_cache_free(cache);

	if (!link)
		return -NLE_OBJ_NOTFOUND;

	*out = link;
	return 0;
}

static int get_ifindex_by_name(struct nl_sock *sk, const char *ifname, int *ifindex)
{
	struct rtnl_link *link = NULL;
	int err;

	err = get_link_by_name(sk, ifname, &link);
	if (err < 0)
		return err;

	*ifindex = rtnl_link_get_ifindex(link);
	rtnl_link_put(link);

	if (*ifindex <= 0)
		return -NLE_OBJ_NOTFOUND;

	return 0;
}

static int opt_u32_field(lua_State *L, int idx, const char *name, uint32_t *out)
{
	lua_Integer v;

	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	v = luaL_checkinteger(L, -1);
	if (v < 0 || v > 0xffffffffLL)
		luaL_error(L, "field '%s' out of uint32 range", name);

	*out = (uint32_t)v;
	lua_pop(L, 1);
	return 1;
}

static int opt_u16_field(lua_State *L, int idx, const char *name, uint16_t *out)
{
	lua_Integer v;

	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	v = luaL_checkinteger(L, -1);
	if (v < 0 || v > 0xffff)
		luaL_error(L, "field '%s' out of uint16 range", name);

	*out = (uint16_t)v;
	lua_pop(L, 1);
	return 1;
}

static int opt_u8_field(lua_State *L, int idx, const char *name, uint8_t *out)
{
	lua_Integer v;

	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	v = luaL_checkinteger(L, -1);
	if (v < 0 || v > 0xff)
		luaL_error(L, "field '%s' out of uint8 range", name);

	*out = (uint8_t)v;
	lua_pop(L, 1);
	return 1;
}

static const char *opt_string_field(lua_State *L, int idx, const char *name)
{
	const char *s;

	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return NULL;
	}

	s = luaL_checkstring(L, -1);
	lua_pop(L, 1);
	return s;
}

static int opt_bool_field(lua_State *L, int idx, const char *name, int *present)
{
	int v;

	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		if (present)
			*present = 0;
		return 0;
	}

	v = lua_toboolean(L, -1);
	lua_pop(L, 1);
	if (present)
		*present = 1;
	return v;
}

static int parse_ipv4_u32(const char *s, uint32_t *out)
{
	struct in_addr addr;

	if (inet_pton(AF_INET, s, &addr) != 1)
		return -NLE_INVAL;

	*out = addr.s_addr;
	return 0;
}

static int set_ipgre_addr_field(lua_State *L, int idx, struct rtnl_link *link,
			       const char *field,
			       int (*setter)(struct rtnl_link *, uint32_t))
{
	const char *s;
	uint32_t addr;
	int err;

	s = opt_string_field(L, idx, field);
	if (!s)
		return 0;

	err = parse_ipv4_u32(s, &addr);
	if (err < 0)
		return err;

	return setter(link, addr);
}

static int set_optional_addr_field(lua_State *L, int idx, struct rtnl_addr *addr,
				  const char *field, const char *alias,
				  int (*setter)(struct rtnl_addr *, struct nl_addr *),
				  struct nl_addr **out)
{
	const char *s;
	struct nl_addr *nladdr = NULL;
	int err;

	if (!idx)
		return 0;

	s = opt_string_field(L, idx, field);
	if (!s && alias)
		s = opt_string_field(L, idx, alias);
	if (!s)
		return 0;

	err = nl_addr_parse(s, AF_UNSPEC, &nladdr);
	if (err < 0)
		return err;

	err = setter(addr, nladdr);
	if (err < 0) {
		nl_addr_put(nladdr);
		return err;
	}

	*out = nladdr;
	return 0;
}

static int set_ipgre_u8_field(lua_State *L, int idx, struct rtnl_link *link,
			     const char *field,
			     int (*setter)(struct rtnl_link *, uint8_t))
{
	uint8_t value;

	if (!opt_u8_field(L, idx, field, &value))
		return 0;

	return setter(link, value);
}

static int set_ipgre_u32_field(lua_State *L, int idx, struct rtnl_link *link,
			      const char *field,
			      int (*setter)(struct rtnl_link *, uint32_t))
{
	uint32_t value;

	if (!opt_u32_field(L, idx, field, &value))
		return 0;

	return setter(link, value);
}

static int l_ifindex(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	struct nl_sock *sk = NULL;
	int ifindex;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_ifindex_by_name(sk, ifname, &ifindex);
	nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);

	lua_pushinteger(L, ifindex);
	return 1;
}

static int l_link_exists(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	struct nl_sock *sk = NULL;
	int ifindex;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_ifindex_by_name(sk, ifname, &ifindex);
	nl_socket_free(sk);

	lua_pushboolean(L, err == 0);
	return 1;
}

static int l_addr_add(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	const char *cidr = luaL_checkstring(L, 2);
	int opts = lua_istable(L, 3) ? abs_index(L, 3) : 0;
	struct nl_sock *sk = NULL;
	struct rtnl_addr *addr = NULL;
	struct nl_addr *local = NULL;
	struct nl_addr *peer = NULL;
	int ifindex;
	int flags = NLM_F_CREATE | NLM_F_EXCL;
	int present;
	int err;

	if (opts && opt_bool_field(L, opts, "replace", &present) && present)
		flags = NLM_F_CREATE | NLM_F_REPLACE;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_ifindex_by_name(sk, ifname, &ifindex);
	if (err < 0)
		goto out;

	err = nl_addr_parse(cidr, AF_UNSPEC, &local);
	if (err < 0)
		goto out;

	addr = rtnl_addr_alloc();
	if (!addr) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_addr_set_ifindex(addr, ifindex);
	err = rtnl_addr_set_local(addr, local);
	if (err < 0)
		goto out;

	if (opts) {
		const char *label = opt_string_field(L, opts, "label");
		if (label) {
			err = rtnl_addr_set_label(addr, label);
			if (err < 0)
				goto out;
		}
	}

	err = set_optional_addr_field(L, opts, addr, "peer", "peer_addr",
				      rtnl_addr_set_peer, &peer);
	if (err < 0)
		goto out;

	err = rtnl_addr_add(sk, addr, flags);

out:
	if (addr)
		rtnl_addr_put(addr);
	if (peer)
		nl_addr_put(peer);
	if (local)
		nl_addr_put(local);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_addr_del(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	const char *cidr = luaL_checkstring(L, 2);
	int opts = lua_istable(L, 3) ? abs_index(L, 3) : 0;
	struct nl_sock *sk = NULL;
	struct rtnl_addr *addr = NULL;
	struct nl_addr *local = NULL;
	struct nl_addr *peer = NULL;
	int ifindex;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_ifindex_by_name(sk, ifname, &ifindex);
	if (err < 0)
		goto out;

	err = nl_addr_parse(cidr, AF_UNSPEC, &local);
	if (err < 0)
		goto out;

	addr = rtnl_addr_alloc();
	if (!addr) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_addr_set_ifindex(addr, ifindex);
	err = rtnl_addr_set_local(addr, local);
	if (err < 0)
		goto out;

	err = set_optional_addr_field(L, opts, addr, "peer", "peer_addr",
				      rtnl_addr_set_peer, &peer);
	if (err < 0)
		goto out;

	err = rtnl_addr_delete(sk, addr, 0);

out:
	if (addr)
		rtnl_addr_put(addr);
	if (peer)
		nl_addr_put(peer);
	if (local)
		nl_addr_put(local);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_bridge_add(lua_State *L)
{
	const char *name = luaL_checkstring(L, 1);
	struct nl_sock *sk = NULL;
	struct rtnl_link *link = NULL;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	link = rtnl_link_bridge_alloc();
	if (!link) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_link_set_name(link, name);
	err = rtnl_link_add(sk, link, NLM_F_CREATE | NLM_F_EXCL);

out:
	if (link)
		rtnl_link_put(link);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_link_del(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	struct nl_sock *sk = NULL;
	struct rtnl_link *link = NULL;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_link_by_name(sk, ifname, &link);
	if (err < 0)
		goto out;

	err = rtnl_link_delete(sk, link);

out:
	if (link)
		rtnl_link_put(link);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_link_set_up(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	int up = lua_isnoneornil(L, 2) ? 1 : lua_toboolean(L, 2);
	struct nl_sock *sk = NULL;
	struct rtnl_link *orig = NULL;
	struct rtnl_link *changes = NULL;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_link_by_name(sk, ifname, &orig);
	if (err < 0)
		goto out;

	changes = rtnl_link_alloc();
	if (!changes) {
		err = -NLE_NOMEM;
		goto out;
	}

	if (up)
		rtnl_link_set_flags(changes, IFF_UP);
	else
		rtnl_link_unset_flags(changes, IFF_UP);

	err = rtnl_link_change(sk, orig, changes, 0);

out:
	if (changes)
		rtnl_link_put(changes);
	if (orig)
		rtnl_link_put(orig);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_link_set_master(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	const char *master = NULL;
	struct nl_sock *sk = NULL;
	struct rtnl_link *orig = NULL;
	struct rtnl_link *changes = NULL;
	int master_ifindex = 0;
	int err;

	if (!lua_isnoneornil(L, 2) && !(lua_isboolean(L, 2) && !lua_toboolean(L, 2))) {
		master = luaL_checkstring(L, 2);
		if (master[0] == '\0')
			master = NULL;
	}

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_link_by_name(sk, ifname, &orig);
	if (err < 0)
		goto out;

	if (master) {
		err = get_ifindex_by_name(sk, master, &master_ifindex);
		if (err < 0)
			goto out;
	}

	changes = rtnl_link_alloc();
	if (!changes) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_link_set_master(changes, master_ifindex);
	err = rtnl_link_change(sk, orig, changes, 0);

out:
	if (changes)
		rtnl_link_put(changes);
	if (orig)
		rtnl_link_put(orig);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int add_gre_common(lua_State *L, int is_gretap)
{
	const char *name = luaL_checkstring(L, 1);
	luaL_checktype(L, 2, LUA_TTABLE);
	int idx = abs_index(L, 2);
	struct nl_sock *sk = NULL;
	struct rtnl_link *link = NULL;
	const char *dev;
	uint16_t iflags = 0, oflags = 0;
	uint32_t key, ikey, okey;
	int have_iflags = 0, have_oflags = 0;
	int err;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	link = is_gretap ? rtnl_link_ipgretap_alloc() : rtnl_link_ipgre_alloc();
	if (!link) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_link_set_name(link, name);

	dev = opt_string_field(L, idx, "dev");
	if (!dev)
		dev = opt_string_field(L, idx, "link");
	if (dev) {
		int ifindex;
		err = get_ifindex_by_name(sk, dev, &ifindex);
		if (err < 0)
			goto out;
		err = rtnl_link_ipgre_set_link(link, (uint32_t)ifindex);
		if (err < 0)
			goto out;
	}

	err = set_ipgre_addr_field(L, idx, link, "local", rtnl_link_ipgre_set_local);
	if (err < 0)
		goto out;
	err = set_ipgre_addr_field(L, idx, link, "local_addr", rtnl_link_ipgre_set_local);
	if (err < 0)
		goto out;
	err = set_ipgre_addr_field(L, idx, link, "remote", rtnl_link_ipgre_set_remote);
	if (err < 0)
		goto out;
	err = set_ipgre_addr_field(L, idx, link, "remote_addr", rtnl_link_ipgre_set_remote);
	if (err < 0)
		goto out;

	err = set_ipgre_u8_field(L, idx, link, "ttl", rtnl_link_ipgre_set_ttl);
	if (err < 0)
		goto out;
	err = set_ipgre_u8_field(L, idx, link, "tos", rtnl_link_ipgre_set_tos);
	if (err < 0)
		goto out;

	{
		int present = 0;
		int pmtudisc = opt_bool_field(L, idx, "pmtudisc", &present);
		if (present) {
			err = rtnl_link_ipgre_set_pmtudisc(link, pmtudisc ? 1 : 0);
			if (err < 0)
				goto out;
		}
	}

	err = set_ipgre_u32_field(L, idx, link, "fwmark", rtnl_link_ipgre_set_fwmark);
	if (err < 0)
		goto out;

	if (opt_u16_field(L, idx, "iflags", &iflags))
		have_iflags = 1;
	if (opt_u16_field(L, idx, "oflags", &oflags))
		have_oflags = 1;

	if (opt_u32_field(L, idx, "key", &key)) {
		err = rtnl_link_ipgre_set_ikey(link, htonl(key));
		if (err < 0)
			goto out;
		err = rtnl_link_ipgre_set_okey(link, htonl(key));
		if (err < 0)
			goto out;
		iflags |= GRE_KEY;
		oflags |= GRE_KEY;
		have_iflags = have_oflags = 1;
	}

	if (opt_u32_field(L, idx, "ikey", &ikey)) {
		err = rtnl_link_ipgre_set_ikey(link, htonl(ikey));
		if (err < 0)
			goto out;
		iflags |= GRE_KEY;
		have_iflags = 1;
	}

	if (opt_u32_field(L, idx, "okey", &okey)) {
		err = rtnl_link_ipgre_set_okey(link, htonl(okey));
		if (err < 0)
			goto out;
		oflags |= GRE_KEY;
		have_oflags = 1;
	}

	if (have_iflags) {
		err = rtnl_link_ipgre_set_iflags(link, iflags);
		if (err < 0)
			goto out;
	}
	if (have_oflags) {
		err = rtnl_link_ipgre_set_oflags(link, oflags);
		if (err < 0)
			goto out;
	}

	err = rtnl_link_add(sk, link, NLM_F_CREATE | NLM_F_EXCL);

out:
	if (link)
		rtnl_link_put(link);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_gre_add(lua_State *L)
{
	return add_gre_common(L, 0);
}

static int l_gretap_add(lua_State *L)
{
	return add_gre_common(L, 1);
}

static const luaL_Reg rtnl_fns[] = {
	{ "addr_add", l_addr_add },
	{ "addr_del", l_addr_del },
	{ "bridge_add", l_bridge_add },
	{ "gre_add", l_gre_add },
	{ "gretap_add", l_gretap_add },
	{ "ifindex", l_ifindex },
	{ "link_del", l_link_del },
	{ "link_exists", l_link_exists },
	{ "link_set_master", l_link_set_master },
	{ "link_set_up", l_link_set_up },
	{ NULL, NULL }
};

int luaopen_rtnl(lua_State *L)
{
	luaL_newlib(L, rtnl_fns);
	lua_pushliteral(L, "0.1.0");
	lua_setfield(L, -2, "_VERSION");
	return 1;
}
