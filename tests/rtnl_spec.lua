local rtnl = require("rtnl")

local names = {
	bridge = "lrtestbr0",
	master = "lrtestbr1",
	gre = "lrtestgre0",
	gretap = "lrtestgt0",
	missing = "lrmissing0",
}

local route_table = 100
local default_route_table = 101
local rule_priority = 10100

local function assert_error_tuple(...)
	local values = { ... }
	assert.is_nil(values[1])
	assert.is_string(values[2])
	assert.is_number(values[3])
end

local function cleanup()
	rtnl.rule_del({
		priority = rule_priority,
		table = route_table,
		family = "inet",
		src = "10.200.0.0/24",
		mark = 42,
		mask = 255,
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

describe("rtnl Lua binding", function()
	before_each(cleanup)
	after_each(cleanup)

	it("exports the expected API", function()
		local expected = {
			"addr_add",
			"addr_del",
			"bridge_add",
			"gre_add",
			"gretap_add",
			"ifindex",
			"link_del",
			"link_exists",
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

	it("sets and clears a bridge master relationship", function()
		assert.is_true(rtnl.bridge_add(names.master))
		assert.is_true(rtnl.gretap_add(names.gretap, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
		}))

		require_link(names.master)
		require_link(names.gretap)

		assert.is_true(rtnl.link_set_master(names.gretap, names.master))
		assert.is_true(rtnl.link_set_master(names.gretap, false))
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

	it("adds and deletes point-to-point addresses", function()
		assert.is_true(rtnl.gre_add(names.gre, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
		}))
		require_link(names.gre)
		assert.is_true(rtnl.link_set_up(names.gre, true))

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
			peer_addr = "10.123.0.6",
		}))

		output = command_output("ip -4 addr show dev " .. names.gre)
		assert.is_not_nil(output:find("10.123.0.5", 1, true))
		assert.is_not_nil(output:find("peer 10.123.0.6", 1, true))

		assert.is_true(rtnl.addr_del(names.gre, "10.123.0.5/30", {
			peer_addr = "10.123.0.6",
		}))

		output = command_output("ip -4 addr show dev " .. names.gre)
		assert.is_nil(output:find("10.123.0.5", 1, true))
	end)

	it("adds, lists, and deletes routes", function()
		assert.is_true(rtnl.gre_add(names.gre, {
			local_addr = "192.0.2.1",
			remote_addr = "192.0.2.2",
		}))
		assert.is_true(rtnl.link_set_up(names.gre, true))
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

		local routes = assert(rtnl.route_list({ table = route_table, family = "inet", dev = names.gre }))
		local route = find_entry(routes, function(entry)
			return entry.dst == "10.201.0.0/24" and entry.gateway == "10.200.0.2"
				and entry.metric == 50 and entry.dev == names.gre
		end)
		assert.is_table(route)
		assert.is_table(route.nexthops)
		assert.is_table(route.metrics)
		assert.are.equal(1400, route.metrics.mtu)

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
		assert_error_tuple(rtnl.route_add({
			dst = "not-a-prefix",
			table = route_table,
		}))
		assert.has_error(function()
			rtnl.rule_add({ table = route_table })
		end, "rule priority is required")
	end)

	it("can be inspected with iproute2 after lifecycle operations", function()
		assert.is_true(rtnl.bridge_add(names.bridge))
		assert.is_true(command_ok("ip link show dev " .. names.bridge .. " >/dev/null 2>&1"))
		assert.is_true(rtnl.link_del(names.bridge))
		assert.is_false(command_ok("ip link show dev " .. names.bridge .. " >/dev/null 2>&1"))
	end)
end)
