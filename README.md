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

Runtime operations require the OpenWrt `lua` package, the full `libnl-route`
package, relevant kernel support, and `CAP_NET_ADMIN`.

### Link functions

- `ifindex(name) -> ifindex | nil, message, errno`
  Returns the interface index for `name`.
- `link_exists(name) -> boolean`
  Returns whether an interface exists.
- `link_del(name) -> true | nil, message, errno`
  Deletes an interface.
- `link_set_up(name, up) -> true | nil, message, errno`
  Sets or clears `IFF_UP`. If `up` is omitted, the link is set up.
- `link_set_master(name, master) -> true | nil, message, errno`
  Attaches `name` to `master`. Pass `false`, `nil`, or an empty string to clear
  the master.

### Address functions

- `addr_add(name, cidr, opts) -> true | nil, message, errno`
  Adds an IPv4 or IPv6 address to `name`.
- `addr_del(name, cidr, opts) -> true | nil, message, errno`
  Deletes an IPv4 or IPv6 address from `name`.

The optional `addr_add()` and `addr_del()` tables accept:

- `replace` boolean, optional. Use netlink replace semantics instead of
  exclusive create semantics. Only used by `addr_add()`.
- `label` string, optional. Only used by `addr_add()`.
- `peer` or `peer_addr` address string, optional. Sets the peer address for
  point-to-point interface addresses.

### Bridge and tunnel functions

- `bridge_add(name) -> true | nil, message, errno`
  Creates a bridge interface.
- `gre_add(name, opts) -> true | nil, message, errno`
  Creates an IPGRE interface.
- `gretap_add(name, opts) -> true | nil, message, errno`
  Creates an IPGRETAP interface.

The `gre_add()` and `gretap_add()` option tables accept:

- `dev` or `link` string, optional. Sets the underlying interface.
- `local` or `local_addr` IPv4 string, optional.
- `remote` or `remote_addr` IPv4 string, optional.
- `ttl` integer from `0` to `255`, optional.
- `tos` integer from `0` to `255`, optional.
- `pmtudisc` boolean, optional.
- `fwmark` integer from `0` to `4294967295`, optional.
- `key` integer from `0` to `4294967295`, optional. Sets both input and output
  GRE keys.
- `ikey` integer from `0` to `4294967295`, optional.
- `okey` integer from `0` to `4294967295`, optional.
- `iflags` integer from `0` to `65535`, optional.
- `oflags` integer from `0` to `65535`, optional.

`key`, `ikey`, and `okey` are host-order integers in Lua and are converted to
network byte order before calling libnl.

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
assert(rtnl.link_del("gre-test"))
```

GRETAP tunnel:

```lua
assert(rtnl.bridge_add("br-test"))
assert(rtnl.gretap_add("gt-test", {
  local_addr = "192.0.2.1",
  remote_addr = "192.0.2.2",
  key = 200,
  ttl = 64
}))
assert(rtnl.link_set_up("gt-test", true))
assert(rtnl.link_set_master("gt-test", "br-test"))
assert(rtnl.link_del("gt-test"))
assert(rtnl.link_del("br-test"))
```
