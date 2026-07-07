# Lua bindings for libnl-route

Small OpenWrt Lua 5.1/LuaJIT C module for selected `libnl-route-3`
operations.

## Development / Docker

Run the Lua binding tests with:

```sh
make -f Makefile.docker test
```

The test target builds `rtnl.so` from `src/` and runs the busted suite in
`tests/`. It uses `docker/test/Dockerfile` and runs the container with
`--cap-add NET_ADMIN`, because the tests create, configure, and delete Linux
network links.

## OpenWRT

The extensionless root `Makefile` is reserved for OpenWrt package integration.
See the upstream [OpenWrt package guide](https://openwrt.org/docs/guide-developer/packages)
for general package buildroot workflow.

To build it from an OpenWrt buildroot, copy this directory into the package
tree:

```sh
cp -a libnl-route-lua /path/to/openwrt/package/lang/libnl-route-lua
```

Then run this from the OpenWrt buildroot root:

```sh
make package/lang/libnl-route-lua/compile CONFIG_PACKAGE_libnl-route-lua=m
```

The Docker development makefile is separate and should be invoked explicitly as
`Makefile.docker`.

## Lua API

Load the module with:

```lua
local rtnl = require "rtnl"
```

Kernel operations return `true` or a result value on success, and
`nil, message, errno` on libnl failures.

Option and filter tables reject unknown fields so misspelled keys fail fast.

Runtime operations require the OpenWrt `lua` package, the full `libnl-route`
package, relevant kernel support, and `CAP_NET_ADMIN`.

### Link functions

- `ifindex(name) -> ifindex | nil, message, errno`
  Returns the interface index for `name`.
- `link_exists(name) -> boolean`
  Returns whether an interface exists.
- `link_del(name) -> true | nil, message, errno`
  Deletes an interface.
- `link_list(filter) -> { link, ... } | nil, message, errno`
  Lists links, optionally filtered by `dev`/`name`, `ifindex`, or `type`.
- `link_set(name, opts) -> true | nil, message, errno`
  Changes link attributes.
- `link_set_up(name, up) -> true | nil, message, errno`
  Sets or clears `IFF_UP`. If `up` is omitted, the link is set up.
- `link_set_master(name, master) -> true | nil, message, errno`
  Attaches `name` to `master`. Pass `false`, `nil`, or an empty string to clear
  the master.

The `link_set()` option table accepts:

- `name` string, optional. Renames the interface.
- `mtu` integer, optional.
- `mac` MAC address string, optional.
- `txqueuelen` integer, optional.
- `up`, `promisc`, `allmulti`, or `noarp` boolean, optional.
- `flags`, `set_flags`, or `unset_flags` integer, string, or array of
  strings/integers, optional.
- `master` string, `false`, `nil`, or empty string, optional.

`link_list()` returns link tables with `name`, `dev`, `ifindex`, `type`, `mtu`,
`txqueuelen`, `mac`, `flags`, `flag_names`, `up`, `operstate`, `carrier`,
`link_ifindex`, `link`, `master_ifindex`, and `master` when present.
The `master` and `master_ifindex` fields can be used to read back bridge
membership.

For GRE and GRETAP links, `link_list()` also returns tunnel fields:
`local_addr`, `remote_addr`, `tunnel_link`, `tunnel_link_ifindex`, `ttl`,
`tos`, `pmtudisc`, `fwmark`, `key`, `ikey`, `okey`, `iflags`, and `oflags`
when present.

### Address functions

- `addr_add(name, cidr, opts) -> true | nil, message, errno`
  Adds an IPv4 or IPv6 address to `name`.
- `addr_del(name, cidr, opts) -> true | nil, message, errno`
  Deletes an IPv4 or IPv6 address from `name`.
- `addr_list(filter) -> { address, ... } | nil, message, errno`
  Lists addresses, optionally filtered by `dev` and `family`.

The optional `addr_add()` and `addr_del()` tables accept:

- `replace` boolean, optional. Use netlink replace semantics instead of
  exclusive create semantics. Only used by `addr_add()`.
- `label` string, optional. Only used by `addr_add()`.
- `peer` address string, optional. Sets the peer address for point-to-point
  interface addresses.
- `scope` integer or one of `global`, `universe`, `site`, `link`, `host`, or
  `nowhere`, optional.
- `flags` integer, string, or array of strings/integers, optional. Supported
  flag strings include `secondary`, `temporary`, `nodad`, `optimistic`,
  `dadfailed`, `homeaddress`, `deprecated`, `tentative`, `permanent`,
  `managetempaddr`, `noprefixroute`, `mcautojoin`, and `stable_privacy`.
- `valid_lifetime` and `preferred_lifetime` integers, optional.
- `broadcast` address string, optional. Only used by `addr_add()`.
- `anycast` address string, optional. Only used by `addr_add()`.
- `multicast` address string, optional. Only used by `addr_add()`.

`addr_list()` returns address tables with `local`, `peer`, `broadcast`,
`anycast`, `multicast`, `dev`, `ifindex`, `family`, `prefixlen`, `scope`,
`flags`, `flag_names`, `valid_lifetime`, `preferred_lifetime`, and `label`
when present.

### Bridge and tunnel functions

- `bridge_add(name, opts) -> true | nil, message, errno`
  Creates a bridge interface.
- `bridge_set(name, opts) -> true | nil, message, errno`
  Changes bridge device attributes.
- `gre_add(name, opts) -> true | nil, message, errno`
  Creates an IPGRE interface.
- `gre_set(name, opts) -> true | nil, message, errno`
  Changes IPGRE tunnel attributes.
- `gre_list(filter) -> { link, ... } | nil, message, errno`
  Lists IPGRE links, optionally filtered by `dev`.
- `gretap_add(name, opts) -> true | nil, message, errno`
  Creates an IPGRETAP interface.
- `gretap_set(name, opts) -> true | nil, message, errno`
  Changes IPGRETAP tunnel attributes.
- `gretap_list(filter) -> { link, ... } | nil, message, errno`
  Lists IPGRETAP links, optionally filtered by `dev`.

The `bridge_add()` and `bridge_set()` option tables accept:

- `stp` boolean, optional.
- `forward_delay` integer seconds, optional.
- `ageing_time` integer seconds, optional.
- `vlan_filtering` boolean, optional.

The `gre_add()`, `gre_set()`, `gretap_add()`, and `gretap_set()` option tables
accept:

- `dev` string, optional. Sets the underlying interface.
- `local_addr` IPv4 string, optional.
- `remote_addr` IPv4 string, optional.
- `ttl` integer from `0` to `255`, optional.
- `tos` integer from `0` to `255`, optional.
- `pmtudisc` boolean, optional.
- `ignore_df` true, optional. Enables `ignore-df`; requires `pmtudisc = false`
  on Linux.
- `fwmark` integer from `0` to `4294967295`, optional.
- `key` integer from `0` to `4294967295`, optional. Sets both input and output
  GRE keys.
- `ikey` integer from `0` to `4294967295`, optional.
- `okey` integer from `0` to `4294967295`, optional.
- `iflags` integer from `0` to `65535`, optional.
- `oflags` integer from `0` to `65535`, optional.

`key`, `ikey`, and `okey` are host-order integers in Lua and are converted to
network byte order before calling libnl.

`ignore_df` is a special case: libnl's GRE helper does not expose this
attribute, so the module applies it with a raw netlink update after the normal
GRE/GRETAP operation. It can be enabled but not cleared through this API, and it
is not returned by `gre_list()`, `gretap_list()`, or `link_list()`.

### Route functions

- `route_add(route) -> true | nil, message, errno`
  Adds a route.
- `route_del(route) -> true | nil, message, errno`
  Deletes a route.
- `route_list(filter) -> { route, ... } | nil, message, errno`
  Lists routes, optionally filtered by `family`, `table`, and `dev`.

Route tables accept:

- `dst` CIDR string, optional. Omit it for a default route.
- `table` integer or table name string, optional. Defaults to `main`.
- `dev` string, optional.
- `gateway` address string, optional.
- `metric` integer, optional. Maps to the Linux route priority/metric.
- `pref_src` address string, optional.
- `src` CIDR string, optional.
- `scope`, `protocol`, and `type` integers, optional.
- `family` as `inet`, `inet6`, or a numeric address family, optional.
- `replace` boolean, optional. Use netlink replace semantics so an existing
  route can be updated, including route metrics.
- `metrics` table, optional. Supported keys are `mtu`, `advmss`, `rtt`,
  `rttvar`, `window`, `cwnd`, `ssthresh`, `hoplimit`, `initcwnd`, `initrwnd`,
  and `rto_min`.

`route_list()` returns route tables with `dst`, `table`, `family`, `dev`,
`gateway`, `metric`, `pref_src`, `src`, `scope`, `protocol`, `type`,
`metrics`, and `nexthops` when present.

### Rule functions

- `rule_add(rule) -> true | nil, message, errno`
  Adds a policy routing rule.
- `rule_del(rule) -> true | nil, message, errno`
  Deletes a policy routing rule.
- `rule_list(filter) -> { rule, ... } | nil, message, errno`
  Lists rules, optionally filtered by `family`, `table`, `priority`, and
  `mark`.

Rule tables accept:

- `priority` integer, required.
- `table` integer or table name string, required for add unless `action` is set.
- `family` as `inet`, `inet6`, or a numeric address family, optional.
- `src` and `dst` CIDR strings, optional.
- `mark` integer, optional.
- `mask` integer, optional.
- `iif` and `oif` interface names, optional.
- `dsfield` integer, optional.
- `action` integer, optional.

Example:

```lua
local rtnl = require "rtnl"

local lo_index = assert(rtnl.ifindex("lo"))
assert(rtnl.link_exists("lo"))

assert(rtnl.bridge_add("br-test"))
assert(rtnl.link_set_up("br-test", true))
assert(rtnl.addr_add("br-test", "192.0.2.10/32"))
assert(rtnl.addr_add("br-test", "2001:db8::10/128"))
assert(rtnl.addr_del("br-test", "192.0.2.10/32"))
assert(rtnl.addr_del("br-test", "2001:db8::10/128"))
assert(rtnl.link_del("br-test"))
```

Link attributes and bridge membership:

```lua
assert(rtnl.bridge_add("br-test", {
  stp = true,
  forward_delay = 4,
  ageing_time = 300,
  vlan_filtering = true
}))

assert(rtnl.link_set("br-test", {
  mtu = 1400,
  txqueuelen = 100,
  mac = "02:11:22:33:44:55",
  up = true
}))

local links = assert(rtnl.link_list({ dev = "br-test" }))
assert(links[1].type == "bridge")

assert(rtnl.link_set_master("gt-test", "br-test"))
local slaves = assert(rtnl.link_list({ dev = "gt-test" }))
assert(slaves[1].master == "br-test")
```

Extended address attributes:

```lua
assert(rtnl.bridge_add("br-test"))
assert(rtnl.addr_add("br-test", "192.0.2.20/24", {
  label = "br-test:1",
  scope = "link",
  flags = { "noprefixroute" },
  valid_lifetime = 3600,
  preferred_lifetime = 1800,
  broadcast = "192.0.2.255"
}))

local addrs = assert(rtnl.addr_list({
  dev = "br-test",
  family = "inet"
}))
assert(rtnl.link_del("br-test"))
```

Route and rule:

```lua
assert(rtnl.route_add({
  dst = "10.201.0.0/24",
  table = 100,
  dev = "gre-test",
  gateway = "10.0.0.2",
  metric = 50,
  metrics = { mtu = 1400 }
}))

assert(rtnl.route_add({
  dst = "10.201.0.0/24",
  table = 100,
  dev = "gre-test",
  gateway = "10.0.0.2",
  metric = 50,
  metrics = { mtu = 1300, advmss = 1260 },
  replace = true
}))

local routes = assert(rtnl.route_list({
  table = 100,
  family = "inet",
  dev = "gre-test"
}))

assert(rtnl.rule_add({
  priority = 10100,
  table = 100,
  family = "inet",
  src = "10.0.0.0/24",
  mark = 42,
  mask = 255
}))

local rules = assert(rtnl.rule_list({
  family = "inet",
  table = 100,
  priority = 10100
}))

assert(rtnl.rule_del({
  priority = 10100,
  table = 100,
  family = "inet",
  src = "10.0.0.0/24",
  mark = 42,
  mask = 255
}))

assert(rtnl.route_del({
  dst = "10.201.0.0/24",
  table = 100,
  dev = "gre-test",
  gateway = "10.0.0.2",
  metric = 50
}))
```

Point-to-point address:

```lua
assert(rtnl.gre_add("gre-test", {
  local_addr = "192.0.2.1",
  remote_addr = "192.0.2.2"
}))
assert(rtnl.addr_add("gre-test", "10.0.0.1/30", {
  peer = "10.0.0.2"
}))
assert(rtnl.addr_del("gre-test", "10.0.0.1/30", {
  peer = "10.0.0.2"
}))
assert(rtnl.link_del("gre-test"))
```

Bridge membership:

```lua
assert(rtnl.bridge_add("br-test"))
assert(rtnl.link_set_up("br-test", true))
assert(rtnl.link_set_master("eth0.10", "br-test"))
assert(rtnl.link_set_master("eth0.10", false))
```

GRE tunnel:

```lua
assert(rtnl.gre_add("gre-test", {
  local_addr = "192.0.2.1",
  remote_addr = "192.0.2.2",
  key = 100,
  ttl = 64,
  pmtudisc = true
}))

local gre_links = assert(rtnl.gre_list({ dev = "gre-test" }))
assert(gre_links[1].key == 100)

assert(rtnl.gre_set("gre-test", {
  local_addr = "192.0.2.3",
  remote_addr = "192.0.2.4",
  key = 101,
  ttl = 63
}))
assert(rtnl.link_del("gre-test"))
```

GRETAP tunnel:

```lua
assert(rtnl.bridge_add("br-test"))
assert(rtnl.gretap_add("gt-test", {
  local_addr = "192.0.2.1",
  remote_addr = "192.0.2.2",
  key = 200,
  ttl = 64,
  pmtudisc = false,
  ignore_df = true
}))
assert(rtnl.link_set_up("gt-test", true))
assert(rtnl.link_set_master("gt-test", "br-test"))

local gt_links = assert(rtnl.gretap_list({ dev = "gt-test" }))
assert(gt_links[1].master == "br-test")

assert(rtnl.gretap_set("gt-test", {
  local_addr = "192.0.2.5",
  remote_addr = "192.0.2.6",
  key = 201
}))
assert(rtnl.link_del("gt-test"))
assert(rtnl.link_del("br-test"))
```
