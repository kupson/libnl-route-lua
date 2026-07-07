local rtnl = require("rtnl")

local names = {
	bridge = "lrtestbr0",
	master = "lrtestbr1",
	renamed = "lrtestbr2",
	gre = "lrtestgre0",
	gretap = "lrtestgt0",
	missing = "lrmissing0",
}

local route_table = 100
local default_route_table = 101
local alias_route_table = 102
local ipv6_route_table = 103
local rule_priority = 10100
local alias_rule_priority = 10101
local ipv6_rule_priority = 10102

local function assert_error_tuple(...)
	local values = { ... }
	assert.is_nil(values[1])
	assert.is_string(values[2])
	assert.is_number(values[3])
end

local function cleanup()
	rtnl.rule_del({
		priority = alias_rule_priority,
		table = alias_route_table,
		family = "inet",
		dst = "10.202.0.0/24",
		mark = 43,
		mask = 255,
		iif = names.gre,
		oif = names.gre,
		dsfield = 16,
	})
	rtnl.rule_del({
		priority = ipv6_rule_priority,
		table = ipv6_route_table,
		family = "inet6",
		src = "2001:db8:200::/64",
		mark = 44,
		mask = 255,
	})
	rtnl.rule_del({
		priority = rule_priority,
		table = route_table,
		family = "inet",
		src = "10.200.0.0/24",
		mark = 42,
		mask = 255,
	})
	rtnl.route_del({
		dst = "10.202.0.0/24",
		table = alias_route_table,
		dev = names.gre,
		metric = 60,
		pref_src = "10.200.0.1",
		scope = 253,
		protocol = 4,
		type = 1,
	})
	rtnl.route_del({
		dst = "2001:db8:201::/64",
		table = ipv6_route_table,
		dev = names.bridge,
		metric = 65,
		family = "inet6",
	})
	rtnl.route_del({
		table = ipv6_route_table,
		dev = names.bridge,
		metric = 76,
		family = "inet6",
	})
	rtnl.route_del({
		dst = "10.201.0.0/24",
		table = route_table,
		dev = names.gre,
		gateway = "10.200.0.2",
		metric = 50,
	})
	rtnl.route_del({
		table = default_route_table,
		dev = names.gre,
		metric = 75,
		family = "inet",
	})
	for _, name in pairs(names) do
		rtnl.link_del(name)
	end
end

local function command_ok(command)
	local ok, _, status = os.execute(command)
	if type(ok) == "number" then
		return ok == 0
	end
	return ok == true or status == 0
end

local function command_output(command)
	local handle = assert(io.popen(command))
	local output = handle:read("*a")
	handle:close()
	return output
end

local function require_link(name)
	assert.is_true(rtnl.link_exists(name))
	assert.is_number(rtnl.ifindex(name))
	assert.is_true(rtnl.ifindex(name) > 0)
end

local function find_entry(entries, predicate)
	for _, entry in ipairs(entries) do
		if predicate(entry) then
			return entry
		end
	end
	return nil
end

local function prepare_gre()
	assert.is_true(rtnl.gre_add(names.gre, {
		local_addr = "192.0.2.1",
		remote_addr = "192.0.2.2",
	}))
	require_link(names.gre)
	assert.is_true(rtnl.link_set_up(names.gre, true))
end

local function prepare_bridge()
	assert.is_true(rtnl.bridge_add(names.bridge))
	require_link(names.bridge)
	assert.is_true(rtnl.link_set_up(names.bridge, true))
end

describe("rtnl Lua binding", function()
	before_each(cleanup)
	after_each(cleanup)

	it("exports the expected API", function()
		local expected = {
			"addr_add",
			"addr_del",
			"addr_list",
			"bridge_add",
			"bridge_set",
			"gre_add",
			"gre_list",
			"gre_set",
			"gretap_add",
			"gretap_list",
			"gretap_set",
			"ifindex",
			"link_del",
			"link_exists",
			"link_list",
			"link_set",
			"link_set_master",
			"link_set_up",
			"route_add",
			"route_del",
			"route_list",
			"rule_add",
			"rule_del",
			"rule_list",
		}

		assert.is_string(rtnl._VERSION)
		for _, name in ipairs(expected) do
			assert.is_function(rtnl[name])
		end
	end)

	it("queries existing and missing links", function()
		assert.is_true(rtnl.link_exists("lo"))
		assert.is_false(rtnl.link_exists(names.missing))

		local ifindex = rtnl.ifindex("lo")
		assert.is_number(ifindex)
		assert.is_true(ifindex > 0)

		assert_error_tuple(rtnl.ifindex(names.missing))
	end)

	it("lists links and changes link attributes", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		require_link(names.bridge)

		assert.is_true(rtnl.link_set(names.bridge, {
			mtu = 1400,
			txqueuelen = 77,
			mac = "02:11:22:33:44:55",
			noarp = true,
			up = true,
		}))

		local links = assert(rtnl.link_list({ dev = names.bridge }))
		local link = find_entry(links, function(entry)
			return entry.name == names.bridge
		end)
		assert.is_table(link)
		assert.are.equal(names.bridge, link.dev)
		assert.are.equal("bridge", link.type)
		assert.are.equal(1400, link.mtu)
		assert.are.equal(77, link.txqueuelen)
		assert.are.equal("02:11:22:33:44:55", link.mac)
		assert.is_true(link.up)
		assert.is_true(link.flag_names.noarp)

		assert.is_true(rtnl.link_set(names.bridge, {
			name = names.renamed,
			unset_flags = "noarp",
		}))
		assert.is_false(rtnl.link_exists(names.bridge))
		assert.is_true(rtnl.link_exists(names.renamed))

		links = assert(rtnl.link_list({ type = "bridge" }))
		link = find_entry(links, function(entry)
			return entry.name == names.renamed
		end)
		assert.is_table(link)
		assert.is_false(link.flag_names.noarp)
	end)

	it("creates, configures, addresses, and deletes a bridge", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		require_link(names.bridge)

		assert.is_true(rtnl.link_set_up(names.bridge, true))
		assert.is_true(rtnl.addr_add(names.bridge, "192.0.2.10/32"))
		assert.is_true(rtnl.addr_add(names.bridge, "2001:db8::10/128"))
		assert.is_true(rtnl.addr_del(names.bridge, "192.0.2.10/32"))
		assert.is_true(rtnl.addr_del(names.bridge, "2001:db8::10/128"))
		assert.is_true(rtnl.link_set_up(names.bridge, false))

		assert.is_true(rtnl.link_del(names.bridge))
		assert.is_false(rtnl.link_exists(names.bridge))
	end)

	it("sets and lists extended address attributes", function()
		prepare_bridge()

		assert.is_true(rtnl.addr_add(names.bridge, "192.0.2.20/24", {
			label = names.bridge .. ":1",
			scope = "link",
			flags = { "noprefixroute", "permanent" },
			valid_lifetime = 3600,
			preferred_lifetime = 1800,
			broadcast = "192.0.2.255",
		}))

		local addrs = assert(rtnl.addr_list({ dev = names.bridge, family = "inet" }))
		local addr = find_entry(addrs, function(entry)
			return entry["local"] == "192.0.2.20/24"
		end)
		assert.is_table(addr)
		assert.are.equal(names.bridge, addr.dev)
		assert.are.equal(names.bridge .. ":1", addr.label)
		assert.are.equal(253, addr.scope)
		assert.are.equal(3600, addr.valid_lifetime)
		assert.are.equal(1800, addr.preferred_lifetime)
		assert.are.equal("192.0.2.255", addr.broadcast)
		assert.is_true(addr.flag_names.noprefixroute)

		assert.is_true(rtnl.addr_del(names.bridge, "192.0.2.20/24", {
			scope = "link",
		}))
	end)

	it("sets bridge device attributes", function()
		assert.is_true(rtnl.bridge_add(names.bridge, {
			stp = true,
			forward_delay = 4,
			ageing_time = 123,
			vlan_filtering = true,
		}))
		require_link(names.bridge)

		local output = command_output("ip -d link show dev " .. names.bridge)
		assert.is_not_nil(output:find("stp_state 1", 1, true))
		assert.is_not_nil(output:find("forward_delay 400", 1, true))
		assert.is_not_nil(output:find("ageing_time 12300", 1, true))
		assert.is_not_nil(output:find("vlan_filtering 1", 1, true))

		assert.is_true(rtnl.bridge_set(names.bridge, {
			stp = false,
			ageing_time = 77,
			vlan_filtering = false,
		}))

		output = command_output("ip -d link show dev " .. names.bridge)
		assert.is_not_nil(output:find("stp_state 0", 1, true))
		assert.is_not_nil(output:find("ageing_time 7700", 1, true))
		assert.is_not_nil(output:find("vlan_filtering 0", 1, true))
	end)

	it("sets and clears a bridge master relationship", function()
		assert.is_true(rtnl.bridge_add(names.master))
		assert.is_true(rtnl.gretap_add(names.gretap, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
		}))

		require_link(names.master)
		require_link(names.gretap)

		assert.is_true(rtnl.link_set_master(names.gretap, names.master))
		local links = assert(rtnl.link_list({ dev = names.gretap }))
		assert.are.equal(names.master, links[1].master)
		assert.are.equal(rtnl.ifindex(names.master), links[1].master_ifindex)

		assert.is_true(rtnl.link_set_master(names.gretap, false))
		links = assert(rtnl.link_list({ dev = names.gretap }))
		assert.is_nil(links[1].master)
		assert.is_nil(links[1].master_ifindex)
	end)

	it("creates and deletes GRE and GRETAP links", function()
		assert.is_true(rtnl.gre_add(names.gre, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
			key = 100,
			ttl = 64,
		}))
		require_link(names.gre)

		assert.is_true(rtnl.gretap_add(names.gretap, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
			key = 200,
			ttl = 64,
		}))
		require_link(names.gretap)

		assert.is_true(rtnl.link_del(names.gre))
		assert.is_true(rtnl.link_del(names.gretap))
		assert.is_false(rtnl.link_exists(names.gre))
		assert.is_false(rtnl.link_exists(names.gretap))
	end)

	it("lists and updates GRE configuration", function()
		assert.is_true(rtnl.gre_add(names.gre, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
			key = 100,
			ttl = 64,
			tos = 16,
			pmtudisc = true,
			fwmark = 123,
		}))

		local gre_links = assert(rtnl.gre_list({ dev = names.gre }))
		assert.are.equal(1, #gre_links)
		local gre = gre_links[1]
		assert.are.equal(names.gre, gre.name)
		assert.are.equal("gre", gre.type)
		assert.are.equal("192.0.2.1", gre.local_addr)
		assert.are.equal("192.0.2.2", gre.remote_addr)
		assert.are.equal(100, gre.key)
		assert.are.equal(100, gre.ikey)
		assert.are.equal(100, gre.okey)
		assert.are.equal(64, gre.ttl)
		assert.are.equal(16, gre.tos)
		assert.is_true(gre.pmtudisc)
		assert.are.equal(123, gre.fwmark)

		assert.is_true(rtnl.gre_set(names.gre, {
			local_addr = "192.0.2.3",
			remote_addr = "192.0.2.4",
			key = 101,
			ttl = 63,
			tos = 8,
			pmtudisc = false,
			fwmark = 124,
		}))

		gre = assert(rtnl.gre_list({ dev = names.gre }))[1]
		assert.are.equal("192.0.2.3", gre.local_addr)
		assert.are.equal("192.0.2.4", gre.remote_addr)
		assert.are.equal(101, gre.key)
		assert.are.equal(63, gre.ttl)
		assert.are.equal(8, gre.tos)
		assert.is_false(gre.pmtudisc)
		assert.are.equal(124, gre.fwmark)

		local links = assert(rtnl.link_list({ dev = names.gre }))
		assert.are.equal("192.0.2.3", links[1].local_addr)
		assert.are.equal("192.0.2.4", links[1].remote_addr)
	end)

	it("lists and updates GRETAP configuration", function()
		assert.is_true(rtnl.gretap_add(names.gretap, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
			ikey = 200,
			okey = 201,
			ttl = 64,
			pmtudisc = false,
			ignore_df = true,
		}))

		local tunnels = assert(rtnl.gretap_list({ dev = names.gretap }))
		assert.are.equal(1, #tunnels)
		local gretap = tunnels[1]
		assert.are.equal(names.gretap, gretap.name)
		assert.are.equal("gretap", gretap.type)
		assert.are.equal("192.0.2.1", gretap.local_addr)
		assert.are.equal("192.0.2.2", gretap.remote_addr)
		assert.are.equal(200, gretap.ikey)
		assert.are.equal(201, gretap.okey)
		assert.is_nil(gretap.key)
		assert.is_false(gretap.pmtudisc)

		local output = command_output("ip -d link show dev " .. names.gretap)
		assert.is_not_nil(output:find("nopmtudisc", 1, true))
		assert.is_not_nil(output:find("ignore-df", 1, true))

		assert.is_true(rtnl.gretap_set(names.gretap, {
			local_addr = "192.0.2.5",
			remote_addr = "192.0.2.6",
			key = 202,
			ttl = 62,
			pmtudisc = false,
			ignore_df = true,
		}))

		gretap = assert(rtnl.gretap_list({ dev = names.gretap }))[1]
		assert.are.equal("192.0.2.5", gretap.local_addr)
		assert.are.equal("192.0.2.6", gretap.remote_addr)
		assert.are.equal(202, gretap.key)
		assert.are.equal(202, gretap.ikey)
		assert.are.equal(202, gretap.okey)
		assert.are.equal(62, gretap.ttl)
		assert.is_false(gretap.pmtudisc)
		output = command_output("ip -d link show dev " .. names.gretap)
		assert.is_not_nil(output:find("ignore-df", 1, true))
	end)

	it("adds and deletes point-to-point addresses", function()
		prepare_gre()

		assert.is_true(rtnl.addr_add(names.gre, "10.123.0.1/30", {
			peer = "10.123.0.2",
		}))

		local output = command_output("ip -4 addr show dev " .. names.gre)
		assert.is_not_nil(output:find("10.123.0.1", 1, true))
		assert.is_not_nil(output:find("peer 10.123.0.2", 1, true))

		assert.is_true(rtnl.addr_del(names.gre, "10.123.0.1/30", {
			peer = "10.123.0.2",
		}))

		assert.is_true(rtnl.addr_add(names.gre, "10.123.0.5/30", {
			peer = "10.123.0.6",
		}))

		output = command_output("ip -4 addr show dev " .. names.gre)
		assert.is_not_nil(output:find("10.123.0.5", 1, true))
		assert.is_not_nil(output:find("peer 10.123.0.6", 1, true))

		assert.is_true(rtnl.addr_del(names.gre, "10.123.0.5/30", {
			peer = "10.123.0.6",
		}))

		output = command_output("ip -4 addr show dev " .. names.gre)
		assert.is_nil(output:find("10.123.0.5", 1, true))
	end)

	it("adds and deletes IPv6 addresses", function()
		prepare_bridge()
		assert.is_true(rtnl.addr_add(names.bridge, "2001:db8:123::1/64", {
			anycast = "2001:db8:123::30",
			multicast = "ff02::1",
		}))

		local output = command_output("ip -6 addr show dev " .. names.bridge)
		assert.is_not_nil(output:find("2001:db8:123::1", 1, true))

		local addrs = assert(rtnl.addr_list({ dev = names.bridge, family = "inet6" }))
		local addr = find_entry(addrs, function(entry)
			return entry["local"] == "2001:db8:123::1/64"
		end)
		assert.is_table(addr)
		assert.are.equal(10, addr.family)

		assert.is_true(rtnl.addr_del(names.bridge, "2001:db8:123::1/64"))
	end)

	it("adds, lists, and deletes routes", function()
		prepare_gre()
		assert.is_true(rtnl.addr_add(names.gre, "10.200.0.1/30", {
			peer = "10.200.0.2",
		}))

		assert.is_true(rtnl.route_add({
			dst = "10.201.0.0/24",
			table = route_table,
			dev = names.gre,
			gateway = "10.200.0.2",
			metric = 50,
			metrics = { mtu = 1400 },
		}))
		assert_error_tuple(rtnl.route_add({
			dst = "10.201.0.0/24",
			table = route_table,
			dev = names.gre,
			gateway = "10.200.0.2",
			metric = 50,
		}))

		local routes = assert(rtnl.route_list({ table = route_table, family = "inet", dev = names.gre }))
		local route = find_entry(routes, function(entry)
			return entry.dst == "10.201.0.0/24" and entry.gateway == "10.200.0.2"
				and entry.metric == 50 and entry.dev == names.gre
		end)
		assert.is_table(route)
		assert.is_table(route.nexthops)
		assert.is_table(route.metrics)
		assert.are.equal(1400, route.metrics.mtu)

		assert.is_true(rtnl.route_add({
			dst = "10.201.0.0/24",
			table = route_table,
			dev = names.gre,
			gateway = "10.200.0.2",
			metric = 50,
			metrics = {
				mtu = 1300,
				advmss = 1260,
			},
			replace = true,
		}))

		routes = assert(rtnl.route_list({ table = route_table, family = "inet", dev = names.gre }))
		route = find_entry(routes, function(entry)
			return entry.dst == "10.201.0.0/24" and entry.gateway == "10.200.0.2"
				and entry.metric == 50 and entry.dev == names.gre
		end)
		assert.is_table(route)
		assert.are.equal(1300, route.metrics.mtu)
		assert.are.equal(1260, route.metrics.advmss)

		assert.is_true(rtnl.route_del({
			dst = "10.201.0.0/24",
			table = route_table,
			dev = names.gre,
			gateway = "10.200.0.2",
			metric = 50,
		}))

		routes = assert(rtnl.route_list({ table = route_table, family = "inet", dev = names.gre }))
		route = find_entry(routes, function(entry)
			return entry.dst == "10.201.0.0/24"
		end)
		assert.is_nil(route)

		assert.is_true(rtnl.route_add({
			table = default_route_table,
			dev = names.gre,
			metric = 75,
			family = "inet",
		}))
		routes = assert(rtnl.route_list({ table = default_route_table, family = "inet", dev = names.gre }))
		route = find_entry(routes, function(entry)
			return entry.dst == "0.0.0.0/0" and entry.metric == 75 and entry.dev == names.gre
		end)
		assert.is_table(route)
		assert.is_true(rtnl.route_del({
			table = default_route_table,
			dev = names.gre,
			metric = 75,
			family = "inet",
		}))
	end)

	it("supports route selectors and additional metrics", function()
		prepare_gre()
		assert.is_true(rtnl.addr_add(names.gre, "10.200.0.1/24"))

		assert.is_true(rtnl.route_add({
			dst = "10.202.0.0/24",
			table = alias_route_table,
			dev = names.gre,
			metric = 60,
			pref_src = "10.200.0.1",
			scope = 253,
			protocol = 4,
			type = 1,
			metrics = {
				mtu = 1400,
				advmss = 1360,
				initcwnd = 10,
				initrwnd = 10,
			},
		}))

		local routes = assert(rtnl.route_list({ table = alias_route_table, family = "inet", dev = names.gre }))
		local route = find_entry(routes, function(entry)
			return entry.dst == "10.202.0.0/24" and entry.metric == 60
		end)
		assert.is_table(route)
		assert.are.equal("10.200.0.1", route.pref_src)
		assert.are.equal(253, route.scope)
		assert.are.equal(4, route.protocol)
		assert.are.equal(1, route.type)
		assert.are.equal(1400, route.metrics.mtu)
		assert.are.equal(1360, route.metrics.advmss)

		assert.is_true(rtnl.route_del({
			dst = "10.202.0.0/24",
			table = alias_route_table,
			dev = names.gre,
			metric = 60,
			pref_src = "10.200.0.1",
			scope = 253,
			protocol = 4,
			type = 1,
		}))
	end)

	it("adds, lists, and deletes IPv6 routes", function()
		prepare_bridge()
		assert.is_true(rtnl.addr_add(names.bridge, "2001:db8:200::1/64"))

		assert.is_true(rtnl.route_add({
			dst = "2001:db8:201::/64",
			table = ipv6_route_table,
			dev = names.bridge,
			metric = 65,
			family = "inet6",
		}))

		local routes = assert(rtnl.route_list({ table = ipv6_route_table, family = "inet6", dev = names.bridge }))
		local route = find_entry(routes, function(entry)
			return entry.dst == "2001:db8:201::/64" and entry.metric == 65
				and entry.dev == names.bridge
		end)
		assert.is_table(route)

		assert.is_true(rtnl.route_del({
			dst = "2001:db8:201::/64",
			table = ipv6_route_table,
			dev = names.bridge,
			metric = 65,
			family = "inet6",
		}))

		assert.is_true(rtnl.route_add({
			table = ipv6_route_table,
			dev = names.bridge,
			metric = 76,
			family = "inet6",
		}))
		routes = assert(rtnl.route_list({ table = ipv6_route_table, family = "inet6", dev = names.bridge }))
		route = find_entry(routes, function(entry)
			return entry.dst == "::/0" and entry.metric == 76
		end)
		assert.is_table(route)
		assert.is_true(rtnl.route_del({
			table = ipv6_route_table,
			dev = names.bridge,
			metric = 76,
			family = "inet6",
		}))
	end)

	it("adds, lists, and deletes policy rules", function()
		assert.is_true(rtnl.rule_add({
			priority = rule_priority,
			table = route_table,
			family = "inet",
			src = "10.200.0.0/24",
			mark = 42,
			mask = 255,
		}))

		local rules = assert(rtnl.rule_list({
			family = "inet",
			table = route_table,
			priority = rule_priority,
			mark = 42,
		}))
		local rule = find_entry(rules, function(entry)
			return entry.priority == rule_priority and entry.table == route_table
				and entry.src == "10.200.0.0/24" and entry.mark == 42
				and entry.mask == 255
		end)
		assert.is_table(rule)

		assert.is_true(rtnl.rule_del({
			priority = rule_priority,
			table = route_table,
			family = "inet",
			src = "10.200.0.0/24",
			mark = 42,
			mask = 255,
		}))

		rules = assert(rtnl.rule_list({
			family = "inet",
			table = route_table,
			priority = rule_priority,
			mark = 42,
		}))
		rule = find_entry(rules, function(entry)
			return entry.priority == rule_priority
		end)
		assert.is_nil(rule)
	end)

	it("supports rule extra selectors", function()
		prepare_gre()

		assert.is_true(rtnl.rule_add({
			priority = alias_rule_priority,
			table = alias_route_table,
			family = "inet",
			dst = "10.202.0.0/24",
			mark = 43,
			mask = 255,
			iif = names.gre,
			oif = names.gre,
			dsfield = 16,
		}))

		local rules = assert(rtnl.rule_list({
			family = "inet",
			table = alias_route_table,
			priority = alias_rule_priority,
			mark = 43,
		}))
		local rule = find_entry(rules, function(entry)
			return entry.priority == alias_rule_priority and entry.table == alias_route_table
				and entry.dst == "10.202.0.0/24" and entry.mark == 43
				and entry.iif == names.gre and entry.oif == names.gre
				and entry.dsfield == 16
		end)
		assert.is_table(rule)

		assert.is_true(rtnl.rule_del({
			priority = alias_rule_priority,
			table = alias_route_table,
			family = "inet",
			dst = "10.202.0.0/24",
			mark = 43,
			mask = 255,
			iif = names.gre,
			oif = names.gre,
			dsfield = 16,
		}))
	end)

	it("adds, lists, and deletes IPv6 policy rules", function()
		assert.is_true(rtnl.rule_add({
			priority = ipv6_rule_priority,
			table = ipv6_route_table,
			family = "inet6",
			src = "2001:db8:200::/64",
			mark = 44,
			mask = 255,
		}))

		local rules = assert(rtnl.rule_list({
			family = "inet6",
			table = ipv6_route_table,
			priority = ipv6_rule_priority,
			mark = 44,
		}))
		local rule = find_entry(rules, function(entry)
			return entry.priority == ipv6_rule_priority and entry.table == ipv6_route_table
				and entry.src == "2001:db8:200::/64" and entry.mark == 44
		end)
		assert.is_table(rule)

		assert.is_true(rtnl.rule_del({
			priority = ipv6_rule_priority,
			table = ipv6_route_table,
			family = "inet6",
			src = "2001:db8:200::/64",
			mark = 44,
			mask = 255,
		}))
	end)

	it("lists routes and rules without filters", function()
		local routes = assert(rtnl.route_list())
		local rules = assert(rtnl.rule_list())

		assert.is_table(routes)
		assert.is_table(rules)
	end)

	it("returns useful errors for duplicate and missing links", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		assert_error_tuple(rtnl.bridge_add(names.bridge))
		assert_error_tuple(rtnl.link_del(names.missing))
	end)

	it("returns useful errors for invalid address and GRE input", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		assert_error_tuple(rtnl.addr_add(names.bridge, "not-an-address"))
		assert_error_tuple(rtnl.gre_add(names.gre, {
			local_addr = "not-an-ip",
			remote_addr = "192.0.2.2",
		}))
		assert_error_tuple(rtnl.addr_add(names.bridge, "192.0.2.10/32", {
			peer = "not-an-address",
		}))
		assert.has_error(function()
			rtnl.addr_add(names.bridge, "192.0.2.10/32", {
				scope = "not-a-scope",
			})
		end, "invalid address scope")
		assert.has_error(function()
			rtnl.addr_add(names.bridge, "192.0.2.10/32", {
				flags = { "not-a-flag" },
			})
		end, "invalid address flag")
		assert_error_tuple(rtnl.route_add({
			dst = "not-a-prefix",
			table = route_table,
		}))
		assert_error_tuple(rtnl.route_add({
			dst = "10.203.0.0/24",
			table = route_table,
			dev = names.missing,
		}))
		assert.has_error(function()
			rtnl.route_add({
				dst = "10.203.0.0/24",
				table = "not-a-table",
			})
		end, "invalid route table")
		assert.has_error(function()
			rtnl.route_list({ family = "not-a-family" })
		end, "invalid address family")
		assert.has_error(function()
			rtnl.rule_add({ table = route_table })
		end, "rule priority is required")
		assert.has_error(function()
			rtnl.rule_add({ priority = 1, table = "not-a-table" })
		end, "invalid route table")
	end)

	it("rejects unknown table fields", function()
		assert.has_error(function()
			rtnl.addr_add("lo", "192.0.2.10/32", {
				unknown = true,
			})
		end, "unknown field 'unknown' in addr_add options table")

		assert.has_error(function()
			rtnl.link_set("lo", {
				unknown = true,
			})
		end, "unknown field 'unknown' in link_set options table")

		assert.has_error(function()
			rtnl.bridge_add(names.bridge, {
				unknown = true,
			})
		end, "unknown field 'unknown' in bridge_add options table")

		assert.has_error(function()
			rtnl.gre_add(names.gre, {
				local_addr = "192.0.2.1",
				remote_addr = "192.0.2.2",
				unknown = true,
				})
			end, "unknown field 'unknown' in gre_add options table")

		assert.has_error(function()
			rtnl.route_add({
				dst = "10.203.0.0/24",
				table = route_table,
				unknown = true,
			})
		end, "unknown field 'unknown' in route_add table")

		assert.has_error(function()
			rtnl.route_add({
				dst = "10.203.0.0/24",
				table = route_table,
				metrics = {
					unknown = 1,
				},
			})
		end, "unknown field 'unknown' in route metrics table")

		assert.has_error(function()
			rtnl.rule_add({
				priority = 1,
				table = route_table,
				unknown = true,
			})
		end, "unknown field 'unknown' in rule_add table")

		assert.has_error(function()
			rtnl.route_list({ unknown = true })
		end, "unknown field 'unknown' in route_list filter table")

		assert.has_error(function()
			rtnl.rule_list({ [1] = "priority" })
		end, "unknown non-string field in rule_list filter table")
	end)

	it("can be inspected with iproute2 after lifecycle operations", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		assert.is_true(command_ok("ip link show dev " .. names.bridge .. " >/dev/null 2>&1"))
		assert.is_true(rtnl.link_del(names.bridge))
		assert.is_false(command_ok("ip link show dev " .. names.bridge .. " >/dev/null 2>&1"))
	end)
end)
