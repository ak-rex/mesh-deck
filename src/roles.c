#include <strings.h>
#include "core.h"
#include "roles.h"

static const role_t ROLES[] = {
	{ROLE_CLIENT, "Client", "Passes on what it hears, unless another node does it first", "passes on when needed", false},
	{ROLE_MUTE, "Client Mute", "Passes on nothing", "passes on nothing", false},
	{ROLE_BASE, "Client Base", "Like Client, but always passes on for nodes you star", "always for starred nodes", false},
	{ROLE_HIDDEN, "Client Hidden", "Passes on your own channels only, never announces itself", "never announces itself", false},
	{ROLE_ROUTER, "Router", "Always passes on, first in line", "always, first in line", false},
	{ROLE_LATE, "Router Late", "Always passes on, after everyone else", "always, after the rest", false},
	{ROLE_TRACKER, "Tracker", "Like Client, sends your position hourly and when you move", "position every hour", true},
	{ROLE_SENSOR, "Sensor", "Like Client, sends battery and uptime hourly", "battery every hour", false},
	{ROLE_LOST, "Lost and Found", "Like Client, posts your position in the chat every 5 minutes", "position in the chat", true},
	{ROLE_TAK, "TAK", "Like Client, announces itself once a day", "announces once a day", false},
	{ROLE_TAK_TRACKER, "TAK Tracker", "Like TAK, sends your position to ATAK every 3 minutes", "position to ATAK", true},
};

static const role_t CORE_ROLES[] = {
	{CORE_COMPANION, "Companion", "Sends and receives for you, passes on nothing", "passes on nothing", false},
	{CORE_REPEATER, "Repeater", "Passes everything on, answers status requests", "passes everything on", false},
	{CORE_ROOM, "Room Server", "Keeps the last 32 posts for people who log in", "keeps the last 32 posts", false},
	{CORE_SENSOR, "Sensor", "Answers battery requests", "answers battery requests", false},
};

int role_count(bool core)
{
	return core ? (int)(sizeof(CORE_ROLES) / sizeof(CORE_ROLES[0])) : (int)(sizeof(ROLES) / sizeof(ROLES[0]));
}

const role_t *role_at(bool core, int i)
{
	if (i < 0 || i >= role_count(core))
		i = 0;
	return core ? &CORE_ROLES[i] : &ROLES[i];
}

int role_index(bool core, int num)
{
	for (int i = 0; i < role_count(core); i++)
		if (role_at(core, i)->num == num)
			return i;
	return 0;
}

int role_find(bool core, const char *name)
{
	for (int i = 0; i < role_count(core); i++)
		if (!strcasecmp(role_at(core, i)->name, name))
			return i;
	return -1;
}
