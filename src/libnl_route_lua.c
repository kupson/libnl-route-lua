// SPDX-License-Identifier: LGPL-2.1+

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_tunnel.h>
#include <linux/netlink.h>
#include <linux/if.h>
#include <linux/if_addr.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include <netlink/attr.h>
#include <netlink/cache.h>
#include <netlink/errno.h>
#include <netlink/msg.h>
#include <netlink/netlink.h>
#include <netlink/socket.h>
#include <netlink/route/addr.h>
#include <netlink/route/link.h>
#include <netlink/route/link/bridge.h>
#include <netlink/route/link/ipgre.h>
#include <netlink/route/nexthop.h>
#include <netlink/route/route.h>
#include <netlink/route/rule.h>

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

static int string_in_list(const char *s, const char *const *allowed)
{
	int i;

	for (i = 0; allowed[i]; i++) {
		if (!strcmp(s, allowed[i]))
			return 1;
	}
	return 0;
}

static void check_table_fields(lua_State *L, int idx, const char *context,
			      const char *const *allowed)
{
	idx = abs_index(L, idx);
	lua_pushnil(L);
	while (lua_next(L, idx) != 0) {
		const char *key;

		if (lua_type(L, -2) != LUA_TSTRING)
			luaL_error(L, "unknown non-string field in %s table", context);

		key = lua_tostring(L, -2);
		if (!string_in_list(key, allowed))
			luaL_error(L, "unknown field '%s' in %s table", key, context);

		lua_pop(L, 1);
	}
}

static const char *const addr_add_fields[] = {
	"replace", "label", "peer", "scope", "flags",
	"valid_lifetime", "preferred_lifetime", "broadcast",
	"anycast", "multicast", NULL
};

static const char *const addr_del_fields[] = {
	"peer", "scope", "flags", "valid_lifetime",
	"preferred_lifetime", NULL
};

static const char *const addr_list_fields[] = {
	"dev", "family", NULL
};

static const char *const bridge_fields[] = {
	"stp", "forward_delay", "ageing_time", "vlan_filtering", NULL
};

static const char *const link_list_fields[] = {
	"dev", "type", "ifindex", NULL
};

static const char *const link_set_fields[] = {
	"name", "mtu", "txqueuelen", "mac", "up", "flags", "set_flags",
	"unset_flags", "master", "promisc", "allmulti", "noarp", NULL
};

static const char *const tunnel_fields[] = {
	"dev", "local_addr", "remote_addr",
	"ttl", "tos", "pmtudisc", "ignore_df",
	"fwmark", "key", "ikey", "okey", "iflags", "oflags", NULL
};

static const char *const tunnel_list_fields[] = {
	"dev", NULL
};

static const char *const route_fields[] = {
	"dst", "table", "dev", "gateway", "metric", "pref_src",
	"src", "scope", "protocol", "type", "family",
	"metrics", "replace", NULL
};

static const char *const route_del_fields[] = {
	"dst", "table", "dev", "gateway", "metric", "pref_src",
	"src", "scope", "protocol", "type", "family",
	"metrics", NULL
};

static const char *const route_metric_fields[] = {
	"mtu", "advmss", "rtt", "rttvar", "window", "cwnd", "ssthresh",
	"hoplimit", "initcwnd", "initrwnd", "rto_min", NULL
};

static const char *const route_list_fields[] = {
	"family", "table", "dev", NULL
};

static const char *const rule_fields[] = {
	"priority", "table", "family", "src", "dst", "mark",
	"mask", "iif", "oif", "dsfield", "action", NULL
};

static const char *const rule_list_fields[] = {
	"family", "table", "priority", "mark", NULL
};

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

static int link_flag_from_string(lua_State *L, const char *s)
{
	if (!strcmp(s, "up"))
		return IFF_UP;
	if (!strcmp(s, "broadcast"))
		return IFF_BROADCAST;
	if (!strcmp(s, "debug"))
		return IFF_DEBUG;
	if (!strcmp(s, "loopback"))
		return IFF_LOOPBACK;
	if (!strcmp(s, "pointopoint") || !strcmp(s, "point_to_point"))
		return IFF_POINTOPOINT;
	if (!strcmp(s, "notrailers"))
		return IFF_NOTRAILERS;
	if (!strcmp(s, "running"))
		return IFF_RUNNING;
	if (!strcmp(s, "noarp"))
		return IFF_NOARP;
	if (!strcmp(s, "promisc"))
		return IFF_PROMISC;
	if (!strcmp(s, "allmulti"))
		return IFF_ALLMULTI;
	if (!strcmp(s, "master"))
		return IFF_MASTER;
	if (!strcmp(s, "slave"))
		return IFF_SLAVE;
	if (!strcmp(s, "multicast"))
		return IFF_MULTICAST;
	if (!strcmp(s, "portsel"))
		return IFF_PORTSEL;
	if (!strcmp(s, "automedia"))
		return IFF_AUTOMEDIA;
	if (!strcmp(s, "dynamic"))
		return IFF_DYNAMIC;
	if (!strcmp(s, "lower_up"))
		return IFF_LOWER_UP;
	if (!strcmp(s, "dormant"))
		return IFF_DORMANT;
	if (!strcmp(s, "echo"))
		return IFF_ECHO;
	return luaL_error(L, "invalid link flag");
}

static unsigned int check_link_flags_value(lua_State *L, int idx)
{
	unsigned int flags = 0;

	if (lua_isnumber(L, idx)) {
		lua_Integer v = luaL_checkinteger(L, idx);
		if (v < 0 || v > 0xffffffffLL)
			luaL_error(L, "link flags out of uint32 range");
		return (unsigned int)v;
	}

	if (lua_isstring(L, idx))
		return (unsigned int)link_flag_from_string(L, lua_tostring(L, idx));

	luaL_checktype(L, idx, LUA_TTABLE);
	lua_pushnil(L);
	while (lua_next(L, idx) != 0) {
		if (lua_isstring(L, -1))
			flags |= (unsigned int)link_flag_from_string(L, lua_tostring(L, -1));
		else {
			lua_Integer v = luaL_checkinteger(L, -1);
			if (v < 0 || v > 0xffffffffLL)
				luaL_error(L, "link flags out of uint32 range");
			flags |= (unsigned int)v;
		}
		lua_pop(L, 1);
	}
	return flags;
}

static int opt_link_flags_field(lua_State *L, int idx, const char *name,
			       unsigned int *out)
{
	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	*out = check_link_flags_value(L, abs_index(L, -1));
	lua_pop(L, 1);
	return 1;
}

static int check_scope_value(lua_State *L, int idx)
{
	if (lua_isnumber(L, idx)) {
		lua_Integer v = luaL_checkinteger(L, idx);
		if (v < 0 || v > 255)
			luaL_error(L, "address scope out of uint8 range");
		return (int)v;
	}
	if (lua_isstring(L, idx)) {
		const char *s = lua_tostring(L, idx);
		if (!strcmp(s, "global") || !strcmp(s, "universe"))
			return RT_SCOPE_UNIVERSE;
		if (!strcmp(s, "site"))
			return RT_SCOPE_SITE;
		if (!strcmp(s, "link"))
			return RT_SCOPE_LINK;
		if (!strcmp(s, "host"))
			return RT_SCOPE_HOST;
		if (!strcmp(s, "nowhere"))
			return RT_SCOPE_NOWHERE;
	}
	return luaL_error(L, "invalid address scope");
}

static int opt_scope_field(lua_State *L, int idx, const char *name, int *out)
{
	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	*out = check_scope_value(L, -1);
	lua_pop(L, 1);
	return 1;
}

static int addr_flag_from_string(lua_State *L, const char *s)
{
	if (!strcmp(s, "secondary") || !strcmp(s, "temporary"))
		return IFA_F_SECONDARY;
	if (!strcmp(s, "nodad"))
		return IFA_F_NODAD;
	if (!strcmp(s, "optimistic"))
		return IFA_F_OPTIMISTIC;
	if (!strcmp(s, "dadfailed"))
		return IFA_F_DADFAILED;
	if (!strcmp(s, "homeaddress"))
		return IFA_F_HOMEADDRESS;
	if (!strcmp(s, "deprecated"))
		return IFA_F_DEPRECATED;
	if (!strcmp(s, "tentative"))
		return IFA_F_TENTATIVE;
	if (!strcmp(s, "permanent"))
		return IFA_F_PERMANENT;
	if (!strcmp(s, "managetempaddr"))
		return IFA_F_MANAGETEMPADDR;
	if (!strcmp(s, "noprefixroute"))
		return IFA_F_NOPREFIXROUTE;
	if (!strcmp(s, "mcautojoin"))
		return IFA_F_MCAUTOJOIN;
	if (!strcmp(s, "stable_privacy"))
		return IFA_F_STABLE_PRIVACY;
	return luaL_error(L, "invalid address flag");
}

static unsigned int check_addr_flags_value(lua_State *L, int idx)
{
	unsigned int flags = 0;

	if (lua_isnumber(L, idx)) {
		lua_Integer v = luaL_checkinteger(L, idx);
		if (v < 0 || v > 0xffffffffLL)
			luaL_error(L, "address flags out of uint32 range");
		return (unsigned int)v;
	}

	if (lua_isstring(L, idx))
		return (unsigned int)addr_flag_from_string(L, lua_tostring(L, idx));

	luaL_checktype(L, idx, LUA_TTABLE);
	lua_pushnil(L);
	while (lua_next(L, idx) != 0) {
		if (lua_isstring(L, -1))
			flags |= (unsigned int)addr_flag_from_string(L, lua_tostring(L, -1));
		else {
			lua_Integer v = luaL_checkinteger(L, -1);
			if (v < 0 || v > 0xffffffffLL)
				luaL_error(L, "address flags out of uint32 range");
			flags |= (unsigned int)v;
		}
		lua_pop(L, 1);
	}
	return flags;
}

static int opt_addr_flags_field(lua_State *L, int idx, const char *name,
			       unsigned int *out)
{
	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}

	*out = check_addr_flags_value(L, abs_index(L, -1));
	lua_pop(L, 1);
	return 1;
}

static int parse_family_value(lua_State *L, int idx, int def)
{
	if (lua_isnoneornil(L, idx))
		return def;
	if (lua_isnumber(L, idx))
		return (int)luaL_checkinteger(L, idx);
	if (lua_isstring(L, idx)) {
		const char *s = lua_tostring(L, idx);
		if (!strcmp(s, "inet") || !strcmp(s, "ipv4"))
			return AF_INET;
		if (!strcmp(s, "inet6") || !strcmp(s, "ipv6"))
			return AF_INET6;
	}
	return luaL_error(L, "invalid address family");
}

static int opt_family_field(lua_State *L, int idx, const char *name, int def)
{
	int family;

	lua_getfield(L, idx, name);
	family = parse_family_value(L, -1, def);
	lua_pop(L, 1);
	return family;
}

static uint32_t check_table_value(lua_State *L, int idx)
{
	if (lua_isnumber(L, idx)) {
		lua_Integer v = luaL_checkinteger(L, idx);
		if (v < 0 || v > 0xffffffffLL)
			luaL_error(L, "route table out of uint32 range");
		return (uint32_t)v;
	}
	if (lua_isstring(L, idx)) {
		const char *s = lua_tostring(L, idx);
		int table = rtnl_route_str2table(s);

		if (table >= 0)
			return (uint32_t)table;
		if (!strcmp(s, "local"))
			return RT_TABLE_LOCAL;
		if (!strcmp(s, "main"))
			return RT_TABLE_MAIN;
		if (!strcmp(s, "default"))
			return RT_TABLE_DEFAULT;
	}
	return luaL_error(L, "invalid route table");
}

static int opt_table_field(lua_State *L, int idx, const char *name,
			  uint32_t def, uint32_t *out)
{
	lua_getfield(L, idx, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		*out = def;
		return 0;
	}

	*out = check_table_value(L, -1);
	lua_pop(L, 1);
	return 1;
}

static int opt_addr_field(lua_State *L, int idx, const char *name,
			 const char *alias, struct nl_addr **out)
{
	const char *s;
	int err;

	s = opt_string_field(L, idx, name);
	if (!s && alias)
		s = opt_string_field(L, idx, alias);
	if (!s)
		return 0;

	err = nl_addr_parse(s, AF_UNSPEC, out);
	if (err < 0)
		return err;

	return 1;
}

static void push_addr_string(lua_State *L, struct nl_addr *addr)
{
	char buf[128];

	if (!addr) {
		lua_pushnil(L);
		return;
	}

	lua_pushstring(L, nl_addr2str(addr, buf, sizeof(buf)));
}

static const char *ifindex_to_name(int ifindex, char *buf, size_t len)
{
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct rtnl_link *link = NULL;
	const char *name = NULL;

	if (open_route_socket(&sk) < 0)
		return NULL;
	if (rtnl_link_alloc_cache(sk, AF_UNSPEC, &cache) < 0)
		goto out;

	link = rtnl_link_get(cache, ifindex);
	if (!link)
		goto out;

	name = rtnl_link_get_name(link);
	if (name)
		snprintf(buf, len, "%s", name);

out:
	if (link)
		rtnl_link_put(link);
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	return name ? buf : NULL;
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

struct addr_extra_refs {
	struct nl_addr *peer;
	struct nl_addr *broadcast;
	struct nl_addr *anycast;
	struct nl_addr *multicast;
};

static int set_addr_extra_fields(lua_State *L, int opts, struct rtnl_addr *addr,
				struct addr_extra_refs *refs, int for_add)
{
	uint32_t u32;
	unsigned int flags;
	int scope;
	int err;

	if (!opts)
		return 0;

	if (opt_scope_field(L, opts, "scope", &scope))
		rtnl_addr_set_scope(addr, scope);

	if (opt_addr_flags_field(L, opts, "flags", &flags))
		rtnl_addr_set_flags(addr, flags);

	if (opt_u32_field(L, opts, "valid_lifetime", &u32))
		rtnl_addr_set_valid_lifetime(addr, u32);
	if (opt_u32_field(L, opts, "preferred_lifetime", &u32))
		rtnl_addr_set_preferred_lifetime(addr, u32);

	err = set_optional_addr_field(L, opts, addr, "peer", NULL,
				      rtnl_addr_set_peer, &refs->peer);
	if (err < 0)
		return err;

	if (!for_add)
		return 0;

	err = set_optional_addr_field(L, opts, addr, "broadcast", NULL,
				      rtnl_addr_set_broadcast, &refs->broadcast);
	if (err < 0)
		return err;
	err = set_optional_addr_field(L, opts, addr, "anycast", NULL,
				      rtnl_addr_set_anycast, &refs->anycast);
	if (err < 0)
		return err;
	err = set_optional_addr_field(L, opts, addr, "multicast", NULL,
				      rtnl_addr_set_multicast, &refs->multicast);
	if (err < 0)
		return err;

	return 0;
}

static void free_addr_extra_refs(struct addr_extra_refs *refs)
{
	if (refs->multicast)
		nl_addr_put(refs->multicast);
	if (refs->anycast)
		nl_addr_put(refs->anycast);
	if (refs->broadcast)
		nl_addr_put(refs->broadcast);
	if (refs->peer)
		nl_addr_put(refs->peer);
}

static uint32_t seconds_to_ticks(uint32_t seconds)
{
	return seconds * 100;
}

static int put_bridge_attrs(lua_State *L, int opts, struct nl_msg *msg)
{
	struct nlattr *linkinfo;
	struct nlattr *data;
	uint32_t u32;
	int bool_value;
	int present;

	linkinfo = nla_nest_start(msg, IFLA_LINKINFO);
	if (!linkinfo)
		return -NLE_NOMEM;

	if (nla_put_string(msg, IFLA_INFO_KIND, "bridge") < 0)
		goto nla_put_failure;

	if (!opts)
		goto out_linkinfo;

	data = nla_nest_start(msg, IFLA_INFO_DATA);
	if (!data)
		goto nla_put_failure;

	bool_value = opt_bool_field(L, opts, "stp", &present);
	if (present) {
		u32 = bool_value ? 1 : 0;
		if (nla_put_u32(msg, IFLA_BR_STP_STATE, u32) < 0)
			goto nla_put_failure;
	}
	if (opt_u32_field(L, opts, "forward_delay", &u32) &&
	    nla_put_u32(msg, IFLA_BR_FORWARD_DELAY, seconds_to_ticks(u32)) < 0)
		goto nla_put_failure;
	if (opt_u32_field(L, opts, "ageing_time", &u32) &&
	    nla_put_u32(msg, IFLA_BR_AGEING_TIME, seconds_to_ticks(u32)) < 0)
		goto nla_put_failure;
	bool_value = opt_bool_field(L, opts, "vlan_filtering", &present);
	if (present) {
		if (nla_put_u8(msg, IFLA_BR_VLAN_FILTERING, bool_value ? 1 : 0) < 0)
			goto nla_put_failure;
	}

	nla_nest_end(msg, data);

out_linkinfo:
	nla_nest_end(msg, linkinfo);
	return 0;

nla_put_failure:
	nla_nest_cancel(msg, linkinfo);
	return -NLE_MSGSIZE;
}

static int bridge_link_request(lua_State *L, struct nl_sock *sk, const char *name,
			      int ifindex, int opts, int flags)
{
	struct nl_msg *msg = NULL;
	struct ifinfomsg ifm = { 0 };
	int err;

	msg = nlmsg_alloc_simple(RTM_NEWLINK, flags | NLM_F_ACK);
	if (!msg)
		return -NLE_NOMEM;

	ifm.ifi_family = AF_UNSPEC;
	ifm.ifi_index = ifindex;
	if (nlmsg_append(msg, &ifm, sizeof(ifm), NLMSG_ALIGNTO) < 0) {
		err = -NLE_MSGSIZE;
		goto out;
	}

	if (name && nla_put_string(msg, IFLA_IFNAME, name) < 0) {
		err = -NLE_MSGSIZE;
		goto out;
	}

	err = put_bridge_attrs(L, opts, msg);
	if (err < 0)
		goto out;

	err = nl_send_auto(sk, msg);
	if (err >= 0)
		err = nl_wait_for_ack(sk);

out:
	if (msg)
		nlmsg_free(msg);
	return err;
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

static void push_ipv4_u32(lua_State *L, uint32_t value)
{
	struct in_addr addr;
	char buf[INET_ADDRSTRLEN];

	addr.s_addr = value;
	if (!inet_ntop(AF_INET, &addr, buf, sizeof(buf))) {
		lua_pushnil(L);
		return;
	}

	lua_pushstring(L, buf);
}

static int set_ipgre_ignore_df(lua_State *L, struct nl_sock *sk, int idx,
			      int ifindex, const char *kind)
{
	struct nl_msg *msg = NULL;
	struct nlattr *linkinfo;
	struct nlattr *data;
	struct ifinfomsg ifm = { 0 };
	int present = 0;
	int pmtu_present = 0;
	int pmtu_value = 1;
	int value;
	int err = 0;

	value = opt_bool_field(L, idx, "ignore_df", &present);
	if (!present)
		return 0;
	if (!value)
		return -NLE_OPNOTSUPP;

	pmtu_value = opt_bool_field(L, idx, "pmtudisc", &pmtu_present) ? 1 : 0;
	if (!pmtu_present || pmtu_value)
		return -NLE_INVAL;

	msg = nlmsg_alloc_simple(RTM_NEWLINK, NLM_F_ACK);
	if (!msg)
		return -NLE_NOMEM;

	ifm.ifi_family = AF_UNSPEC;
	ifm.ifi_index = ifindex;
	if (nlmsg_append(msg, &ifm, sizeof(ifm), NLMSG_ALIGNTO) < 0) {
		err = -NLE_MSGSIZE;
		goto out;
	}

	linkinfo = nla_nest_start(msg, IFLA_LINKINFO);
	if (!linkinfo) {
		err = -NLE_NOMEM;
		goto out;
	}
	if (nla_put_string(msg, IFLA_INFO_KIND, kind) < 0)
		goto nla_put_failure;

	data = nla_nest_start(msg, IFLA_INFO_DATA);
	if (!data)
		goto nla_put_failure;
	if (pmtu_present && nla_put_u8(msg, IFLA_GRE_PMTUDISC, pmtu_value) < 0)
		goto nla_put_failure;
	if (nla_put_u8(msg, IFLA_GRE_IGNORE_DF, value ? 1 : 0) < 0)
		goto nla_put_failure;
	nla_nest_end(msg, data);
	nla_nest_end(msg, linkinfo);

	err = nl_send_auto(sk, msg);
	if (err >= 0)
		err = nl_wait_for_ack(sk);
	if (err == -NLE_EXIST)
		err = 0;
	goto out;

nla_put_failure:
	nla_nest_cancel(msg, linkinfo);
	err = -NLE_MSGSIZE;

out:
	if (msg)
		nlmsg_free(msg);
	return err;
}

static int apply_ipgre_options(lua_State *L, struct nl_sock *sk, int idx,
			      struct rtnl_link *link)
{
	const char *dev;
	uint16_t iflags = 0, oflags = 0;
	uint32_t key, ikey, okey;
	int have_iflags = 0, have_oflags = 0;
	int err;

	dev = opt_string_field(L, idx, "dev");
	if (dev) {
		int ifindex;
		err = get_ifindex_by_name(sk, dev, &ifindex);
		if (err < 0)
			return err;
		err = rtnl_link_ipgre_set_link(link, (uint32_t)ifindex);
		if (err < 0)
			return err;
	}

	err = set_ipgre_addr_field(L, idx, link, "local_addr", rtnl_link_ipgre_set_local);
	if (err < 0)
		return err;
	err = set_ipgre_addr_field(L, idx, link, "remote_addr", rtnl_link_ipgre_set_remote);
	if (err < 0)
		return err;

	err = set_ipgre_u8_field(L, idx, link, "ttl", rtnl_link_ipgre_set_ttl);
	if (err < 0)
		return err;
	err = set_ipgre_u8_field(L, idx, link, "tos", rtnl_link_ipgre_set_tos);
	if (err < 0)
		return err;

	{
		int present = 0;
		int pmtudisc = opt_bool_field(L, idx, "pmtudisc", &present);
		if (present) {
			err = rtnl_link_ipgre_set_pmtudisc(link, pmtudisc ? 1 : 0);
			if (err < 0)
				return err;
		}
	}
	err = set_ipgre_u32_field(L, idx, link, "fwmark", rtnl_link_ipgre_set_fwmark);
	if (err < 0)
		return err;

	if (opt_u16_field(L, idx, "iflags", &iflags))
		have_iflags = 1;
	if (opt_u16_field(L, idx, "oflags", &oflags))
		have_oflags = 1;

	if (opt_u32_field(L, idx, "key", &key)) {
		err = rtnl_link_ipgre_set_ikey(link, htonl(key));
		if (err < 0)
			return err;
		err = rtnl_link_ipgre_set_okey(link, htonl(key));
		if (err < 0)
			return err;
		iflags |= GRE_KEY;
		oflags |= GRE_KEY;
		have_iflags = have_oflags = 1;
	}

	if (opt_u32_field(L, idx, "ikey", &ikey)) {
		err = rtnl_link_ipgre_set_ikey(link, htonl(ikey));
		if (err < 0)
			return err;
		iflags |= GRE_KEY;
		have_iflags = 1;
	}

	if (opt_u32_field(L, idx, "okey", &okey)) {
		err = rtnl_link_ipgre_set_okey(link, htonl(okey));
		if (err < 0)
			return err;
		oflags |= GRE_KEY;
		have_oflags = 1;
	}

	if (have_iflags) {
		err = rtnl_link_ipgre_set_iflags(link, iflags);
		if (err < 0)
			return err;
	}
	if (have_oflags) {
		err = rtnl_link_ipgre_set_oflags(link, oflags);
		if (err < 0)
			return err;
	}

	return 0;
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
	struct addr_extra_refs refs = { 0 };
	int ifindex;
	int flags = NLM_F_CREATE | NLM_F_EXCL;
	int present;
	int err;

	if (opts)
		check_table_fields(L, opts, "addr_add options", addr_add_fields);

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

	err = set_addr_extra_fields(L, opts, addr, &refs, 1);
	if (err < 0)
		goto out;

	err = rtnl_addr_add(sk, addr, flags);

out:
	if (addr)
		rtnl_addr_put(addr);
	free_addr_extra_refs(&refs);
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
	struct addr_extra_refs refs = { 0 };
	int ifindex;
	int err;

	if (opts)
		check_table_fields(L, opts, "addr_del options", addr_del_fields);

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

	err = set_addr_extra_fields(L, opts, addr, &refs, 0);
	if (err < 0)
		goto out;

	err = rtnl_addr_delete(sk, addr, 0);

out:
	if (addr)
		rtnl_addr_put(addr);
	free_addr_extra_refs(&refs);
	if (local)
		nl_addr_put(local);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static void push_addr_flags_table(lua_State *L, unsigned int flags)
{
	lua_newtable(L);
	lua_pushboolean(L, flags & IFA_F_SECONDARY);
	lua_setfield(L, -2, "secondary");
	lua_pushboolean(L, flags & IFA_F_NODAD);
	lua_setfield(L, -2, "nodad");
	lua_pushboolean(L, flags & IFA_F_OPTIMISTIC);
	lua_setfield(L, -2, "optimistic");
	lua_pushboolean(L, flags & IFA_F_DADFAILED);
	lua_setfield(L, -2, "dadfailed");
	lua_pushboolean(L, flags & IFA_F_HOMEADDRESS);
	lua_setfield(L, -2, "homeaddress");
	lua_pushboolean(L, flags & IFA_F_DEPRECATED);
	lua_setfield(L, -2, "deprecated");
	lua_pushboolean(L, flags & IFA_F_TENTATIVE);
	lua_setfield(L, -2, "tentative");
	lua_pushboolean(L, flags & IFA_F_PERMANENT);
	lua_setfield(L, -2, "permanent");
	lua_pushboolean(L, flags & IFA_F_MANAGETEMPADDR);
	lua_setfield(L, -2, "managetempaddr");
	lua_pushboolean(L, flags & IFA_F_NOPREFIXROUTE);
	lua_setfield(L, -2, "noprefixroute");
	lua_pushboolean(L, flags & IFA_F_MCAUTOJOIN);
	lua_setfield(L, -2, "mcautojoin");
	lua_pushboolean(L, flags & IFA_F_STABLE_PRIVACY);
	lua_setfield(L, -2, "stable_privacy");
}

static void push_addr_field(lua_State *L, struct rtnl_addr *addr,
			   const char *field,
			   struct nl_addr *(*getter)(struct rtnl_addr *))
{
	struct nl_addr *nladdr = getter(addr);

	if (!nladdr)
		return;

	push_addr_string(L, nladdr);
	lua_setfield(L, -2, field);
}

static void push_addr_table(lua_State *L, struct rtnl_addr *addr)
{
	char ifname[IFNAMSIZ];
	char *label;
	int ifindex;

	lua_newtable(L);

	push_addr_field(L, addr, "local", rtnl_addr_get_local);
	push_addr_field(L, addr, "peer", rtnl_addr_get_peer);
	push_addr_field(L, addr, "broadcast", rtnl_addr_get_broadcast);
	push_addr_field(L, addr, "anycast", rtnl_addr_get_anycast);
	push_addr_field(L, addr, "multicast", rtnl_addr_get_multicast);

	ifindex = rtnl_addr_get_ifindex(addr);
	lua_pushinteger(L, ifindex);
	lua_setfield(L, -2, "ifindex");
	if (ifindex_to_name(ifindex, ifname, sizeof(ifname))) {
		lua_pushstring(L, ifname);
		lua_setfield(L, -2, "dev");
	}

	lua_pushinteger(L, rtnl_addr_get_family(addr));
	lua_setfield(L, -2, "family");
	lua_pushinteger(L, rtnl_addr_get_prefixlen(addr));
	lua_setfield(L, -2, "prefixlen");
	lua_pushinteger(L, rtnl_addr_get_scope(addr));
	lua_setfield(L, -2, "scope");
	lua_pushinteger(L, rtnl_addr_get_flags(addr));
	lua_setfield(L, -2, "flags");
	push_addr_flags_table(L, rtnl_addr_get_flags(addr));
	lua_setfield(L, -2, "flag_names");
	lua_pushinteger(L, rtnl_addr_get_valid_lifetime(addr));
	lua_setfield(L, -2, "valid_lifetime");
	lua_pushinteger(L, rtnl_addr_get_preferred_lifetime(addr));
	lua_setfield(L, -2, "preferred_lifetime");

	label = rtnl_addr_get_label(addr);
	if (label) {
		lua_pushstring(L, label);
		lua_setfield(L, -2, "label");
	}
}

static int addr_matches_filter(struct rtnl_addr *addr, int family, int ifindex)
{
	if (family != AF_UNSPEC && rtnl_addr_get_family(addr) != family)
		return 0;
	if (ifindex > 0 && rtnl_addr_get_ifindex(addr) != ifindex)
		return 0;
	return 1;
}

static int l_addr_list(lua_State *L)
{
	int filter = lua_istable(L, 1) ? abs_index(L, 1) : 0;
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct nl_object *obj;
	int family = AF_UNSPEC;
	int ifindex = 0;
	int err;
	int i = 1;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	if (filter) {
		const char *dev;

		check_table_fields(L, filter, "addr_list filter", addr_list_fields);
		family = opt_family_field(L, filter, "family", AF_UNSPEC);
		dev = opt_string_field(L, filter, "dev");
		if (dev) {
			err = get_ifindex_by_name(sk, dev, &ifindex);
			if (err < 0)
				goto out;
		}
	}

	err = rtnl_addr_alloc_cache(sk, &cache);
	if (err < 0)
		goto out;

	lua_newtable(L);
	for (obj = nl_cache_get_first(cache); obj; obj = nl_cache_get_next(obj)) {
		struct rtnl_addr *addr = (struct rtnl_addr *)obj;
		if (!addr_matches_filter(addr, family, ifindex))
			continue;
		push_addr_table(L, addr);
		lua_rawseti(L, -2, i++);
	}

out:
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);
	return 1;
}

static void push_link_flags_table(lua_State *L, unsigned int flags)
{
	lua_newtable(L);
	lua_pushboolean(L, flags & IFF_UP);
	lua_setfield(L, -2, "up");
	lua_pushboolean(L, flags & IFF_BROADCAST);
	lua_setfield(L, -2, "broadcast");
	lua_pushboolean(L, flags & IFF_LOOPBACK);
	lua_setfield(L, -2, "loopback");
	lua_pushboolean(L, flags & IFF_POINTOPOINT);
	lua_setfield(L, -2, "pointopoint");
	lua_pushboolean(L, flags & IFF_RUNNING);
	lua_setfield(L, -2, "running");
	lua_pushboolean(L, flags & IFF_NOARP);
	lua_setfield(L, -2, "noarp");
	lua_pushboolean(L, flags & IFF_PROMISC);
	lua_setfield(L, -2, "promisc");
	lua_pushboolean(L, flags & IFF_ALLMULTI);
	lua_setfield(L, -2, "allmulti");
	lua_pushboolean(L, flags & IFF_MASTER);
	lua_setfield(L, -2, "master");
	lua_pushboolean(L, flags & IFF_SLAVE);
	lua_setfield(L, -2, "slave");
	lua_pushboolean(L, flags & IFF_MULTICAST);
	lua_setfield(L, -2, "multicast");
	lua_pushboolean(L, flags & IFF_LOWER_UP);
	lua_setfield(L, -2, "lower_up");
	lua_pushboolean(L, flags & IFF_DORMANT);
	lua_setfield(L, -2, "dormant");
}

static void push_ipgre_config(lua_State *L, struct rtnl_link *link, struct nl_cache *cache)
{
	char buf[IFNAMSIZ];
	uint32_t u32;
	uint16_t iflags;
	uint16_t oflags;

	if (!rtnl_link_is_ipgre(link) && !rtnl_link_is_ipgretap(link))
		return;

	push_ipv4_u32(L, rtnl_link_ipgre_get_local(link));
	lua_setfield(L, -2, "local_addr");
	push_ipv4_u32(L, rtnl_link_ipgre_get_remote(link));
	lua_setfield(L, -2, "remote_addr");

	u32 = rtnl_link_ipgre_get_link(link);
	if (u32 > 0) {
		lua_pushinteger(L, u32);
		lua_setfield(L, -2, "tunnel_link_ifindex");
		if (rtnl_link_i2name(cache, (int)u32, buf, sizeof(buf))) {
			lua_pushstring(L, buf);
			lua_setfield(L, -2, "tunnel_link");
		}
	}

	lua_pushinteger(L, rtnl_link_ipgre_get_ttl(link));
	lua_setfield(L, -2, "ttl");
	lua_pushinteger(L, rtnl_link_ipgre_get_tos(link));
	lua_setfield(L, -2, "tos");
	lua_pushboolean(L, rtnl_link_ipgre_get_pmtudisc(link));
	lua_setfield(L, -2, "pmtudisc");

	if (rtnl_link_ipgre_get_fwmark(link, &u32) == 0) {
		lua_pushinteger(L, u32);
		lua_setfield(L, -2, "fwmark");
	}

	iflags = rtnl_link_ipgre_get_iflags(link);
	oflags = rtnl_link_ipgre_get_oflags(link);
	lua_pushinteger(L, iflags);
	lua_setfield(L, -2, "iflags");
	lua_pushinteger(L, oflags);
	lua_setfield(L, -2, "oflags");

	lua_pushinteger(L, ntohl(rtnl_link_ipgre_get_ikey(link)));
	lua_setfield(L, -2, "ikey");
	lua_pushinteger(L, ntohl(rtnl_link_ipgre_get_okey(link)));
	lua_setfield(L, -2, "okey");
	if ((iflags & GRE_KEY) && (oflags & GRE_KEY) &&
	    rtnl_link_ipgre_get_ikey(link) == rtnl_link_ipgre_get_okey(link)) {
		lua_pushinteger(L, ntohl(rtnl_link_ipgre_get_ikey(link)));
		lua_setfield(L, -2, "key");
	}
}

static void push_link_table(lua_State *L, struct rtnl_link *link, struct nl_cache *cache)
{
	char buf[128];
	struct nl_addr *addr;
	const char *s;
	int ifindex;
	int linked_ifindex;
	int master_ifindex;
	unsigned int flags;

	lua_newtable(L);

	s = rtnl_link_get_name(link);
	if (s) {
		lua_pushstring(L, s);
		lua_setfield(L, -2, "name");
		lua_pushstring(L, s);
		lua_setfield(L, -2, "dev");
	}

	ifindex = rtnl_link_get_ifindex(link);
	lua_pushinteger(L, ifindex);
	lua_setfield(L, -2, "ifindex");

	s = rtnl_link_get_type(link);
	if (s) {
		lua_pushstring(L, s);
		lua_setfield(L, -2, "type");
	}

	lua_pushinteger(L, rtnl_link_get_mtu(link));
	lua_setfield(L, -2, "mtu");
	lua_pushinteger(L, rtnl_link_get_txqlen(link));
	lua_setfield(L, -2, "txqueuelen");

	addr = rtnl_link_get_addr(link);
	if (addr) {
		lua_pushstring(L, nl_addr2str(addr, buf, sizeof(buf)));
		lua_setfield(L, -2, "mac");
	}

	flags = rtnl_link_get_flags(link);
	lua_pushinteger(L, flags);
	lua_setfield(L, -2, "flags");
	push_link_flags_table(L, flags);
	lua_setfield(L, -2, "flag_names");
	lua_pushboolean(L, flags & IFF_UP);
	lua_setfield(L, -2, "up");

	lua_pushinteger(L, rtnl_link_get_operstate(link));
	lua_setfield(L, -2, "operstate");
	lua_pushinteger(L, rtnl_link_get_carrier(link));
	lua_setfield(L, -2, "carrier");

	linked_ifindex = rtnl_link_get_link(link);
	if (linked_ifindex > 0) {
		lua_pushinteger(L, linked_ifindex);
		lua_setfield(L, -2, "link_ifindex");
		if (rtnl_link_i2name(cache, linked_ifindex, buf, sizeof(buf))) {
			lua_pushstring(L, buf);
			lua_setfield(L, -2, "link");
		}
	}

	master_ifindex = rtnl_link_get_master(link);
	if (master_ifindex > 0) {
		lua_pushinteger(L, master_ifindex);
		lua_setfield(L, -2, "master_ifindex");
		if (rtnl_link_i2name(cache, master_ifindex, buf, sizeof(buf))) {
			lua_pushstring(L, buf);
			lua_setfield(L, -2, "master");
		}
	}

	push_ipgre_config(L, link, cache);
}

static int link_matches_filter(struct rtnl_link *link, const char *name,
			      const char *type, int ifindex)
{
	const char *link_name;
	const char *link_type;

	if (ifindex > 0 && rtnl_link_get_ifindex(link) != ifindex)
		return 0;
	if (name) {
		link_name = rtnl_link_get_name(link);
		if (!link_name || strcmp(link_name, name))
			return 0;
	}
	if (type) {
		link_type = rtnl_link_get_type(link);
		if (!link_type || strcmp(link_type, type))
			return 0;
	}
	return 1;
}

static int l_link_list(lua_State *L)
{
	int filter = lua_istable(L, 1) ? abs_index(L, 1) : 0;
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct nl_object *obj;
	const char *name = NULL;
	const char *type = NULL;
	int ifindex = 0;
	int err;
	int i = 1;

	if (filter) {
		uint32_t u32;

		check_table_fields(L, filter, "link_list filter", link_list_fields);
		name = opt_string_field(L, filter, "dev");
		type = opt_string_field(L, filter, "type");
		if (opt_u32_field(L, filter, "ifindex", &u32)) {
			if (u32 > 0x7fffffffU)
				return luaL_error(L, "field 'ifindex' out of int range");
			ifindex = (int)u32;
		}
	}

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = rtnl_link_alloc_cache(sk, AF_UNSPEC, &cache);
	if (err < 0)
		goto out;

	lua_newtable(L);
	for (obj = nl_cache_get_first(cache); obj; obj = nl_cache_get_next(obj)) {
		struct rtnl_link *link = (struct rtnl_link *)obj;
		if (!link_matches_filter(link, name, type, ifindex))
			continue;
		push_link_table(L, link, cache);
		lua_rawseti(L, -2, i++);
	}

out:
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);
	return 1;
}

static int l_bridge_add(lua_State *L)
{
	const char *name = luaL_checkstring(L, 1);
	int opts = lua_istable(L, 2) ? abs_index(L, 2) : 0;
	struct nl_sock *sk = NULL;
	int err;

	if (opts)
		check_table_fields(L, opts, "bridge_add options", bridge_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = bridge_link_request(L, sk, name, 0, opts, NLM_F_CREATE | NLM_F_EXCL);

	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_bridge_set(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	int idx;
	struct nl_sock *sk = NULL;
	int ifindex;
	int err;

	luaL_checktype(L, 2, LUA_TTABLE);
	idx = abs_index(L, 2);
	check_table_fields(L, idx, "bridge_set options", bridge_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_ifindex_by_name(sk, ifname, &ifindex);
	if (err < 0)
		goto out;

	err = bridge_link_request(L, sk, NULL, ifindex, idx, 0);

out:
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

static int l_link_set(lua_State *L)
{
	const char *ifname = luaL_checkstring(L, 1);
	int opts;
	struct nl_sock *sk = NULL;
	struct rtnl_link *orig = NULL;
	struct rtnl_link *changes = NULL;
	struct nl_addr *addr = NULL;
	const char *s;
	uint32_t u32;
	unsigned int flags;
	int bool_value;
	int present;
	int err;

	luaL_checktype(L, 2, LUA_TTABLE);
	opts = abs_index(L, 2);
	check_table_fields(L, opts, "link_set options", link_set_fields);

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

	s = opt_string_field(L, opts, "name");
	if (s)
		rtnl_link_set_name(changes, s);

	if (opt_u32_field(L, opts, "mtu", &u32))
		rtnl_link_set_mtu(changes, u32);
	if (opt_u32_field(L, opts, "txqueuelen", &u32))
		rtnl_link_set_txqlen(changes, u32);

	s = opt_string_field(L, opts, "mac");
	if (s) {
		err = nl_addr_parse(s, AF_UNSPEC, &addr);
		if (err < 0)
			goto out;
		rtnl_link_set_addr(changes, addr);
	}

	if (opt_bool_field(L, opts, "up", NULL)) {
		rtnl_link_set_flags(changes, IFF_UP);
	} else {
		lua_getfield(L, opts, "up");
		if (!lua_isnil(L, -1) && !lua_toboolean(L, -1))
			rtnl_link_unset_flags(changes, IFF_UP);
		lua_pop(L, 1);
	}

	if (opt_link_flags_field(L, opts, "flags", &flags))
		rtnl_link_set_flags(changes, flags);
	if (opt_link_flags_field(L, opts, "set_flags", &flags))
		rtnl_link_set_flags(changes, flags);
	if (opt_link_flags_field(L, opts, "unset_flags", &flags))
		rtnl_link_unset_flags(changes, flags);

	lua_getfield(L, opts, "master");
	if (!lua_isnil(L, -1)) {
		int master_ifindex = 0;
		if (!(lua_isboolean(L, -1) && !lua_toboolean(L, -1))) {
			const char *master = luaL_checkstring(L, -1);
			if (master[0] != '\0') {
				err = get_ifindex_by_name(sk, master, &master_ifindex);
				if (err < 0) {
					lua_pop(L, 1);
					goto out;
				}
			}
		}
		rtnl_link_set_master(changes, master_ifindex);
	}
	lua_pop(L, 1);

	bool_value = opt_bool_field(L, opts, "promisc", &present);
	if (present) {
		if (bool_value)
			rtnl_link_set_flags(changes, IFF_PROMISC);
		else
			rtnl_link_unset_flags(changes, IFF_PROMISC);
	}
	bool_value = opt_bool_field(L, opts, "allmulti", &present);
	if (present) {
		if (bool_value)
			rtnl_link_set_flags(changes, IFF_ALLMULTI);
		else
			rtnl_link_unset_flags(changes, IFF_ALLMULTI);
	}
	bool_value = opt_bool_field(L, opts, "noarp", &present);
	if (present) {
		if (bool_value)
			rtnl_link_set_flags(changes, IFF_NOARP);
		else
			rtnl_link_unset_flags(changes, IFF_NOARP);
	}

	err = rtnl_link_change(sk, orig, changes, 0);

out:
	if (addr)
		nl_addr_put(addr);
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
	int err;

	check_table_fields(L, idx, is_gretap ? "gretap_add options" : "gre_add options",
			   tunnel_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	link = is_gretap ? rtnl_link_ipgretap_alloc() : rtnl_link_ipgre_alloc();
	if (!link) {
		err = -NLE_NOMEM;
		goto out;
	}

	rtnl_link_set_name(link, name);

	err = apply_ipgre_options(L, sk, idx, link);
	if (err < 0)
		goto out;

	err = rtnl_link_add(sk, link, NLM_F_CREATE | NLM_F_EXCL);
	if (err >= 0) {
		int ifindex;
		err = get_ifindex_by_name(sk, name, &ifindex);
		if (err >= 0)
			err = set_ipgre_ignore_df(L, sk, idx, ifindex,
						  is_gretap ? "gretap" : "gre");
	}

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

static int set_gre_common(lua_State *L, int is_gretap)
{
	const char *name = luaL_checkstring(L, 1);
	int idx;
	struct nl_sock *sk = NULL;
	struct rtnl_link *orig = NULL;
	struct rtnl_link *changes = NULL;
	int ifindex;
	int err;

	luaL_checktype(L, 2, LUA_TTABLE);
	idx = abs_index(L, 2);
	check_table_fields(L, idx, is_gretap ? "gretap_set options" : "gre_set options",
			   tunnel_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = get_link_by_name(sk, name, &orig);
	if (err < 0)
		goto out;
	ifindex = rtnl_link_get_ifindex(orig);

	if (is_gretap && !rtnl_link_is_ipgretap(orig)) {
		err = -NLE_OPNOTSUPP;
		goto out;
	}
	if (!is_gretap && !rtnl_link_is_ipgre(orig)) {
		err = -NLE_OPNOTSUPP;
		goto out;
	}

	changes = is_gretap ? rtnl_link_ipgretap_alloc() : rtnl_link_ipgre_alloc();
	if (!changes) {
		err = -NLE_NOMEM;
		goto out;
	}

	err = apply_ipgre_options(L, sk, idx, changes);
	if (err < 0)
		goto out;

	err = rtnl_link_change(sk, orig, changes, 0);
	if (err == -NLE_EXIST)
		err = 0;
	if (err >= 0)
		err = set_ipgre_ignore_df(L, sk, idx, ifindex,
					  is_gretap ? "gretap" : "gre");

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

static int l_gre_set(lua_State *L)
{
	return set_gre_common(L, 0);
}

static int l_gretap_set(lua_State *L)
{
	return set_gre_common(L, 1);
}

static int list_tunnel_common(lua_State *L, int is_gretap)
{
	int filter = lua_istable(L, 1) ? abs_index(L, 1) : 0;
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct nl_object *obj;
	const char *name = NULL;
	int err;
	int i = 1;

	if (filter) {
		check_table_fields(L, filter,
				   is_gretap ? "gretap_list filter" : "gre_list filter",
				   tunnel_list_fields);
		name = opt_string_field(L, filter, "dev");
	}

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = rtnl_link_alloc_cache(sk, AF_UNSPEC, &cache);
	if (err < 0)
		goto out;

	lua_newtable(L);
	for (obj = nl_cache_get_first(cache); obj; obj = nl_cache_get_next(obj)) {
		struct rtnl_link *link = (struct rtnl_link *)obj;
		const char *link_name;

		if (is_gretap) {
			if (!rtnl_link_is_ipgretap(link))
				continue;
		} else if (!rtnl_link_is_ipgre(link)) {
			continue;
		}

		if (name) {
			link_name = rtnl_link_get_name(link);
			if (!link_name || strcmp(link_name, name))
				continue;
		}

		push_link_table(L, link, cache);
		lua_rawseti(L, -2, i++);
	}

out:
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);
	return 1;
}

static int l_gre_list(lua_State *L)
{
	return list_tunnel_common(L, 0);
}

static int l_gretap_list(lua_State *L)
{
	return list_tunnel_common(L, 1);
}

struct route_metric_def {
	const char *name;
	int id;
};

static const struct route_metric_def route_metrics[] = {
	{ "mtu", RTAX_MTU },
	{ "advmss", RTAX_ADVMSS },
	{ "rtt", RTAX_RTT },
	{ "rttvar", RTAX_RTTVAR },
	{ "window", RTAX_WINDOW },
	{ "cwnd", RTAX_CWND },
	{ "ssthresh", RTAX_SSTHRESH },
	{ "hoplimit", RTAX_HOPLIMIT },
	{ "initcwnd", RTAX_INITCWND },
	{ "initrwnd", RTAX_INITRWND },
	{ "rto_min", RTAX_RTO_MIN },
	{ NULL, 0 }
};

static int set_route_metrics(lua_State *L, int idx, struct rtnl_route *route)
{
	const struct route_metric_def *metric;
	uint32_t value;
	int metrics_idx;
	int err;

	lua_getfield(L, idx, "metrics");
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}
	luaL_checktype(L, -1, LUA_TTABLE);
	metrics_idx = abs_index(L, -1);
	check_table_fields(L, metrics_idx, "route metrics", route_metric_fields);

	for (metric = route_metrics; metric->name; metric++) {
		if (opt_u32_field(L, metrics_idx, metric->name, &value)) {
			err = rtnl_route_set_metric(route, metric->id, value);
			if (err < 0) {
				lua_pop(L, 1);
				return err;
			}
		}
	}

	lua_pop(L, 1);
	return 0;
}

static int parse_route(lua_State *L, int idx, struct nl_sock *sk,
		      struct rtnl_route **out)
{
	struct rtnl_route *route = NULL;
	struct rtnl_nexthop *nh = NULL;
	struct nl_addr *dst = NULL, *src = NULL, *pref_src = NULL, *gateway = NULL;
	uint32_t value;
	uint8_t u8;
	int family = AF_UNSPEC;
	int explicit_family;
	int err = 0;
	int have_nh = 0;

	idx = abs_index(L, idx);
	luaL_checktype(L, idx, LUA_TTABLE);

	route = rtnl_route_alloc();
	if (!route)
		return -NLE_NOMEM;

	explicit_family = opt_family_field(L, idx, "family", AF_UNSPEC);

	err = opt_addr_field(L, idx, "dst", NULL, &dst);
	if (err < 0)
		goto out;
	if (dst) {
		family = nl_addr_get_family(dst);
		err = rtnl_route_set_dst(route, dst);
		if (err < 0)
			goto out;
	}

	err = opt_addr_field(L, idx, "src", NULL, &src);
	if (err < 0)
		goto out;
	if (src) {
		if (family == AF_UNSPEC)
			family = nl_addr_get_family(src);
		err = rtnl_route_set_src(route, src);
		if (err < 0)
			goto out;
	}

	err = opt_addr_field(L, idx, "pref_src", NULL, &pref_src);
	if (err < 0)
		goto out;
	if (pref_src) {
		if (family == AF_UNSPEC)
			family = nl_addr_get_family(pref_src);
		err = rtnl_route_set_pref_src(route, pref_src);
		if (err < 0)
			goto out;
	}

	err = opt_addr_field(L, idx, "gateway", NULL, &gateway);
	if (err < 0)
		goto out;
	if (gateway && family == AF_UNSPEC)
		family = nl_addr_get_family(gateway);

	if (explicit_family != AF_UNSPEC)
		family = explicit_family;
	if (family == AF_UNSPEC)
		family = AF_INET;

	if (!dst) {
		err = nl_addr_parse(family == AF_INET6 ? "::/0" : "0.0.0.0/0",
				    AF_UNSPEC, &dst);
		if (err < 0)
			goto out;
		err = rtnl_route_set_dst(route, dst);
		if (err < 0)
			goto out;
	}

	err = rtnl_route_set_family(route, (uint8_t)family);
	if (err < 0)
		goto out;

	opt_table_field(L, idx, "table", RT_TABLE_MAIN, &value);
	rtnl_route_set_table(route, value);

	if (opt_u32_field(L, idx, "metric", &value))
		rtnl_route_set_priority(route, value);
	if (opt_u8_field(L, idx, "scope", &u8))
		rtnl_route_set_scope(route, u8);
	if (opt_u8_field(L, idx, "protocol", &u8))
		rtnl_route_set_protocol(route, u8);
	if (opt_u8_field(L, idx, "type", &u8)) {
		err = rtnl_route_set_type(route, u8);
		if (err < 0)
			goto out;
	}

	err = set_route_metrics(L, idx, route);
	if (err < 0)
		goto out;

	if (gateway || opt_string_field(L, idx, "dev")) {
		nh = rtnl_route_nh_alloc();
		if (!nh) {
			err = -NLE_NOMEM;
			goto out;
		}

		if (gateway)
			rtnl_route_nh_set_gateway(nh, gateway);

		{
			const char *dev = opt_string_field(L, idx, "dev");
			if (dev) {
				int ifindex;
				err = get_ifindex_by_name(sk, dev, &ifindex);
				if (err < 0)
					goto out;
				rtnl_route_nh_set_ifindex(nh, ifindex);
			}
		}

		rtnl_route_add_nexthop(route, nh);
		nh = NULL;
		have_nh = 1;
	}

	if (!have_nh && opt_string_field(L, idx, "dev")) {
		err = -NLE_INVAL;
		goto out;
	}

	*out = route;
	route = NULL;

out:
	if (nh)
		rtnl_route_nh_free(nh);
	if (route)
		rtnl_route_put(route);
	if (gateway)
		nl_addr_put(gateway);
	if (pref_src)
		nl_addr_put(pref_src);
	if (src)
		nl_addr_put(src);
	if (dst)
		nl_addr_put(dst);
	return err;
}

static int l_route_add(lua_State *L)
{
	struct nl_sock *sk = NULL;
	struct rtnl_route *route = NULL;
	int idx;
	int present;
	int flags = NLM_F_CREATE | NLM_F_EXCL;
	int err;

	luaL_checktype(L, 1, LUA_TTABLE);
	idx = abs_index(L, 1);
	check_table_fields(L, idx, "route_add", route_fields);
	if (opt_bool_field(L, idx, "replace", &present) && present)
		flags = NLM_F_CREATE | NLM_F_REPLACE;

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = parse_route(L, idx, sk, &route);
	if (err >= 0)
		err = rtnl_route_add(sk, route, flags);

	if (route)
		rtnl_route_put(route);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_route_del(lua_State *L)
{
	struct nl_sock *sk = NULL;
	struct rtnl_route *route = NULL;
	int idx;
	int err;

	luaL_checktype(L, 1, LUA_TTABLE);
	idx = abs_index(L, 1);
	check_table_fields(L, idx, "route_del", route_del_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = parse_route(L, idx, sk, &route);
	if (err >= 0)
		err = rtnl_route_delete(sk, route, 0);

	if (route)
		rtnl_route_put(route);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static void push_route_metrics(lua_State *L, struct rtnl_route *route)
{
	const struct route_metric_def *metric;
	uint32_t value;

	lua_newtable(L);
	for (metric = route_metrics; metric->name; metric++) {
		if (rtnl_route_get_metric(route, metric->id, &value) == 0) {
			lua_pushinteger(L, value);
			lua_setfield(L, -2, metric->name);
		}
	}
}

static void push_route_table(lua_State *L, struct rtnl_route *route)
{
	struct nl_addr *addr;
	int n_nh, i;

	lua_newtable(L);

	addr = rtnl_route_get_dst(route);
	if (addr) {
		char buf[128];
		const char *dst = nl_addr2str(addr, buf, sizeof(buf));
		if (!strcmp(dst, "none"))
			lua_pushstring(L, rtnl_route_get_family(route) == AF_INET6 ?
				       "::/0" : "0.0.0.0/0");
		else
			lua_pushstring(L, dst);
		lua_setfield(L, -2, "dst");
	}

	lua_pushinteger(L, rtnl_route_get_table(route));
	lua_setfield(L, -2, "table");
	lua_pushinteger(L, rtnl_route_get_family(route));
	lua_setfield(L, -2, "family");
	lua_pushinteger(L, rtnl_route_get_scope(route));
	lua_setfield(L, -2, "scope");
	lua_pushinteger(L, rtnl_route_get_protocol(route));
	lua_setfield(L, -2, "protocol");
	lua_pushinteger(L, rtnl_route_get_type(route));
	lua_setfield(L, -2, "type");
	lua_pushinteger(L, rtnl_route_get_priority(route));
	lua_setfield(L, -2, "metric");

	addr = rtnl_route_get_pref_src(route);
	if (addr) {
		push_addr_string(L, addr);
		lua_setfield(L, -2, "pref_src");
	}
	addr = rtnl_route_get_src(route);
	if (addr) {
		push_addr_string(L, addr);
		lua_setfield(L, -2, "src");
	}

	push_route_metrics(L, route);
	lua_setfield(L, -2, "metrics");

	lua_newtable(L);
	n_nh = rtnl_route_get_nnexthops(route);
	for (i = 0; i < n_nh; i++) {
		struct rtnl_nexthop *nh = rtnl_route_nexthop_n(route, i);
		char ifname[IFNAMSIZ];
		int ifindex;

		lua_newtable(L);
		ifindex = rtnl_route_nh_get_ifindex(nh);
		if (ifindex > 0) {
			lua_pushinteger(L, ifindex);
			lua_setfield(L, -2, "ifindex");
			if (ifindex_to_name(ifindex, ifname, sizeof(ifname))) {
				lua_pushstring(L, ifname);
				lua_setfield(L, -2, "dev");
			}
		}
		addr = rtnl_route_nh_get_gateway(nh);
		if (addr) {
			push_addr_string(L, addr);
			lua_setfield(L, -2, "gateway");
		}
		lua_pushinteger(L, rtnl_route_nh_get_weight(nh));
		lua_setfield(L, -2, "weight");
		lua_rawseti(L, -2, i + 1);
	}
	lua_setfield(L, -2, "nexthops");

	if (n_nh > 0) {
		struct rtnl_nexthop *nh = rtnl_route_nexthop_n(route, 0);
		char ifname[IFNAMSIZ];
		int ifindex = rtnl_route_nh_get_ifindex(nh);
		addr = rtnl_route_nh_get_gateway(nh);
		if (addr) {
			push_addr_string(L, addr);
			lua_setfield(L, -2, "gateway");
		}
		if (ifindex > 0 && ifindex_to_name(ifindex, ifname, sizeof(ifname))) {
			lua_pushstring(L, ifname);
			lua_setfield(L, -2, "dev");
		}
	}
}

static int route_matches_filter(struct rtnl_route *route, int have_table,
			       uint32_t table, int family, int ifindex)
{
	int i, n_nh;

	if (family != AF_UNSPEC && rtnl_route_get_family(route) != family)
		return 0;
	if (have_table && rtnl_route_get_table(route) != table)
		return 0;
	if (ifindex <= 0)
		return 1;

	n_nh = rtnl_route_get_nnexthops(route);
	for (i = 0; i < n_nh; i++) {
		struct rtnl_nexthop *nh = rtnl_route_nexthop_n(route, i);
		if (rtnl_route_nh_get_ifindex(nh) == ifindex)
			return 1;
	}

	return 0;
}

static int l_route_list(lua_State *L)
{
	int filter = lua_istable(L, 1) ? abs_index(L, 1) : 0;
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct nl_object *obj;
	uint32_t table = 0;
	int have_table = 0;
	int family = AF_UNSPEC;
	int ifindex = 0;
	int err;
	int i = 1;

	if (filter) {
		check_table_fields(L, filter, "route_list filter", route_list_fields);
		have_table = opt_table_field(L, filter, "table", 0, &table);
		family = opt_family_field(L, filter, "family", AF_UNSPEC);
		{
			const char *dev = opt_string_field(L, filter, "dev");
			if (dev) {
				err = open_route_socket(&sk);
				if (err < 0)
					return push_nl_error(L, err);
				err = get_ifindex_by_name(sk, dev, &ifindex);
				if (err < 0) {
					nl_socket_free(sk);
					return push_nl_error(L, err);
				}
				nl_socket_free(sk);
				sk = NULL;
			}
		}
	}

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = rtnl_route_alloc_cache(sk, family, 0, &cache);
	if (err < 0)
		goto out;

	lua_newtable(L);
	for (obj = nl_cache_get_first(cache); obj; obj = nl_cache_get_next(obj)) {
		struct rtnl_route *route = (struct rtnl_route *)obj;
		if (!route_matches_filter(route, have_table, table, family, ifindex))
			continue;
		push_route_table(L, route);
		lua_rawseti(L, -2, i++);
	}

out:
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);
	return 1;
}

static int parse_rule(lua_State *L, int idx, struct rtnl_rule **out, int for_add)
{
	struct rtnl_rule *rule = NULL;
	struct nl_addr *src = NULL, *dst = NULL;
	uint32_t value;
	uint8_t u8;
	int family;
	int err = 0;
	int have_priority;
	int have_table;
	int have_action;

	idx = abs_index(L, idx);
	luaL_checktype(L, idx, LUA_TTABLE);

	rule = rtnl_rule_alloc();
	if (!rule)
		return -NLE_NOMEM;

	family = opt_family_field(L, idx, "family", AF_UNSPEC);

	err = opt_addr_field(L, idx, "src", NULL, &src);
	if (err < 0)
		goto out;
	if (src) {
		if (family == AF_UNSPEC)
			family = nl_addr_get_family(src);
		err = rtnl_rule_set_src(rule, src);
		if (err < 0)
			goto out;
	}

	err = opt_addr_field(L, idx, "dst", NULL, &dst);
	if (err < 0)
		goto out;
	if (dst) {
		if (family == AF_UNSPEC)
			family = nl_addr_get_family(dst);
		err = rtnl_rule_set_dst(rule, dst);
		if (err < 0)
			goto out;
	}

	if (family == AF_UNSPEC)
		family = AF_INET;
	rtnl_rule_set_family(rule, family);

	have_priority = opt_u32_field(L, idx, "priority", &value);
	if (!have_priority)
		luaL_error(L, "rule priority is required");
	rtnl_rule_set_prio(rule, value);

	have_table = opt_table_field(L, idx, "table", 0, &value);
	if (have_table)
		rtnl_rule_set_table(rule, value);

	have_action = opt_u8_field(L, idx, "action", &u8);
	if (have_action)
		rtnl_rule_set_action(rule, u8);
	if (for_add && !have_table && !have_action)
		luaL_error(L, "rule table or action is required");

	if (opt_u32_field(L, idx, "mark", &value))
		rtnl_rule_set_mark(rule, value);
	if (opt_u32_field(L, idx, "mask", &value))
		rtnl_rule_set_mask(rule, value);
	if (opt_u8_field(L, idx, "dsfield", &u8))
		rtnl_rule_set_dsfield(rule, u8);

	{
		const char *ifname = opt_string_field(L, idx, "iif");
		if (ifname) {
			err = rtnl_rule_set_iif(rule, ifname);
			if (err < 0)
				goto out;
		}
		ifname = opt_string_field(L, idx, "oif");
		if (ifname) {
			err = rtnl_rule_set_oif(rule, ifname);
			if (err < 0)
				goto out;
		}
	}

	*out = rule;
	rule = NULL;

out:
	if (rule)
		rtnl_rule_put(rule);
	if (dst)
		nl_addr_put(dst);
	if (src)
		nl_addr_put(src);
	return err;
}

static int l_rule_add(lua_State *L)
{
	struct nl_sock *sk = NULL;
	struct rtnl_rule *rule = NULL;
	int idx;
	int err;

	luaL_checktype(L, 1, LUA_TTABLE);
	idx = abs_index(L, 1);
	check_table_fields(L, idx, "rule_add", rule_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = parse_rule(L, idx, &rule, 1);
	if (err >= 0)
		err = rtnl_rule_add(sk, rule, NLM_F_CREATE | NLM_F_EXCL);

	if (rule)
		rtnl_rule_put(rule);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static int l_rule_del(lua_State *L)
{
	struct nl_sock *sk = NULL;
	struct rtnl_rule *rule = NULL;
	int idx;
	int err;

	luaL_checktype(L, 1, LUA_TTABLE);
	idx = abs_index(L, 1);
	check_table_fields(L, idx, "rule_del", rule_fields);

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = parse_rule(L, idx, &rule, 0);
	if (err >= 0)
		err = rtnl_rule_delete(sk, rule, 0);

	if (rule)
		rtnl_rule_put(rule);
	if (sk)
		nl_socket_free(sk);

	if (err < 0)
		return push_nl_error(L, err);
	return push_ok(L);
}

static void push_family_name(lua_State *L, int family)
{
	if (family == AF_INET)
		lua_pushliteral(L, "inet");
	else if (family == AF_INET6)
		lua_pushliteral(L, "inet6");
	else
		lua_pushinteger(L, family);
}

static void push_rule_table(lua_State *L, struct rtnl_rule *rule)
{
	struct nl_addr *addr;
	char *ifname;

	lua_newtable(L);

	lua_pushinteger(L, rtnl_rule_get_prio(rule));
	lua_setfield(L, -2, "priority");
	lua_pushinteger(L, rtnl_rule_get_table(rule));
	lua_setfield(L, -2, "table");
	push_family_name(L, rtnl_rule_get_family(rule));
	lua_setfield(L, -2, "family");
	lua_pushinteger(L, rtnl_rule_get_mark(rule));
	lua_setfield(L, -2, "mark");
	lua_pushinteger(L, rtnl_rule_get_mask(rule));
	lua_setfield(L, -2, "mask");
	lua_pushinteger(L, rtnl_rule_get_dsfield(rule));
	lua_setfield(L, -2, "dsfield");
	lua_pushinteger(L, rtnl_rule_get_action(rule));
	lua_setfield(L, -2, "action");

	addr = rtnl_rule_get_src(rule);
	if (addr) {
		push_addr_string(L, addr);
		lua_setfield(L, -2, "src");
	}
	addr = rtnl_rule_get_dst(rule);
	if (addr) {
		push_addr_string(L, addr);
		lua_setfield(L, -2, "dst");
	}
	ifname = rtnl_rule_get_iif(rule);
	if (ifname) {
		lua_pushstring(L, ifname);
		lua_setfield(L, -2, "iif");
	}
	ifname = rtnl_rule_get_oif(rule);
	if (ifname) {
		lua_pushstring(L, ifname);
		lua_setfield(L, -2, "oif");
	}
}

static int rule_matches_filter(struct rtnl_rule *rule, int family,
			      int have_table, uint32_t table,
			      int have_prio, uint32_t prio,
			      int have_mark, uint32_t mark)
{
	if (family != AF_UNSPEC && rtnl_rule_get_family(rule) != family)
		return 0;
	if (have_table && rtnl_rule_get_table(rule) != table)
		return 0;
	if (have_prio && rtnl_rule_get_prio(rule) != prio)
		return 0;
	if (have_mark && rtnl_rule_get_mark(rule) != mark)
		return 0;
	return 1;
}

static int l_rule_list(lua_State *L)
{
	int filter = lua_istable(L, 1) ? abs_index(L, 1) : 0;
	struct nl_sock *sk = NULL;
	struct nl_cache *cache = NULL;
	struct nl_object *obj;
	uint32_t table = 0, prio = 0, mark = 0;
	int have_table = 0, have_prio = 0, have_mark = 0;
	int family = AF_UNSPEC;
	int err;
	int i = 1;

	if (filter) {
		check_table_fields(L, filter, "rule_list filter", rule_list_fields);
		have_table = opt_table_field(L, filter, "table", 0, &table);
		have_prio = opt_u32_field(L, filter, "priority", &prio);
		have_mark = opt_u32_field(L, filter, "mark", &mark);
		family = opt_family_field(L, filter, "family", AF_UNSPEC);
	}

	err = open_route_socket(&sk);
	if (err < 0)
		return push_nl_error(L, err);

	err = rtnl_rule_alloc_cache(sk, family, &cache);
	if (err < 0)
		goto out;

	lua_newtable(L);
	for (obj = nl_cache_get_first(cache); obj; obj = nl_cache_get_next(obj)) {
		struct rtnl_rule *rule = (struct rtnl_rule *)obj;
		if (!rule_matches_filter(rule, family, have_table, table,
					 have_prio, prio, have_mark, mark))
			continue;
		push_rule_table(L, rule);
		lua_rawseti(L, -2, i++);
	}

out:
	if (cache)
		nl_cache_free(cache);
	if (sk)
		nl_socket_free(sk);
	if (err < 0)
		return push_nl_error(L, err);
	return 1;
}

static const luaL_Reg rtnl_fns[] = {
	{ "addr_add", l_addr_add },
	{ "addr_del", l_addr_del },
	{ "addr_list", l_addr_list },
	{ "bridge_add", l_bridge_add },
	{ "bridge_set", l_bridge_set },
	{ "gre_add", l_gre_add },
	{ "gre_list", l_gre_list },
	{ "gre_set", l_gre_set },
	{ "gretap_add", l_gretap_add },
	{ "gretap_list", l_gretap_list },
	{ "gretap_set", l_gretap_set },
	{ "ifindex", l_ifindex },
	{ "link_del", l_link_del },
	{ "link_exists", l_link_exists },
	{ "link_list", l_link_list },
	{ "link_set", l_link_set },
	{ "link_set_master", l_link_set_master },
	{ "link_set_up", l_link_set_up },
	{ "route_add", l_route_add },
	{ "route_del", l_route_del },
	{ "route_list", l_route_list },
	{ "rule_add", l_rule_add },
	{ "rule_del", l_rule_del },
	{ "rule_list", l_rule_list },
	{ NULL, NULL }
};

int luaopen_rtnl(lua_State *L)
{
	luaL_newlib(L, rtnl_fns);
	lua_pushliteral(L, "0.1.0");
	lua_setfield(L, -2, "_VERSION");
	return 1;
}
