MODULE := rtnl.so
OBJS := libnl_route_lua.o

CPPFLAGS += $(LUA_CFLAGS) $(LIBNL_CFLAGS)
LDLIBS += $(LUA_LIBS) $(LIBNL_LIBS)

all: $(MODULE)

$(MODULE): $(OBJS)
	$(CC) -shared -o $@ $(OBJS) $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(MODULE)
