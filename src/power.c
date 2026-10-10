// SPDX-License-Identifier: GPL-3.0-or-later
#include "power.h"

/* logind's D-Bus API, shared by elogind and systemd-logind. */
#define LOGIND_NAME "org.freedesktop.login1"
#define LOGIND_PATH "/org/freedesktop/login1"
#define LOGIND_MANAGER "org.freedesktop.login1.Manager"

static const struct {
	const char *label;
	const char *icon;
	const char *method;
	const char *can_method;
	const char *failed;
} actions[PORTER_POWER_N_ACTIONS] = {
	[PORTER_POWER_SUSPEND] = { "Sleep", "porter-suspend-symbolic", "Suspend", "CanSuspend",
	                           "Couldn't sleep." },
	[PORTER_POWER_REBOOT] = { "Restart", "porter-reboot-symbolic", "Reboot", "CanReboot",
	                          "Couldn't restart." },
	[PORTER_POWER_POWEROFF] = { "Shut down", "porter-poweroff-symbolic", "PowerOff", "CanPowerOff",
	                            "Couldn't shut down." },
};

typedef struct {
	PorterPowerAction action;
	PorterPowerAvailableFunc available;
	PorterPowerDoneFunc done;
	gpointer data;
} Call;

const char *
porter_power_label(PorterPowerAction action)
{
	return actions[action].label;
}

const char *
porter_power_icon(PorterPowerAction action)
{
	return actions[action].icon;
}

const char *
porter_power_failed_message(PorterPowerAction action)
{
	return actions[action].failed;
}

static GDBusConnection *
system_bus(GError **error)
{
	static GDBusConnection *bus;
	if (bus == NULL)
		bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, error);
	return bus;
}

static void
on_can_reply(GObject *source, GAsyncResult *result, gpointer user_data)
{
	g_autofree Call *call = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
	if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;

	gboolean available = FALSE;
	if (reply != NULL) {
		const char *answer;
		g_variant_get(reply, "(&s)", &answer);
		/* "challenge" needs a polkit agent, which a greeter or locker
		 * doesn't have. */
		available = g_str_equal(answer, "yes");
		g_debug("logind %s: %s", actions[call->action].can_method, answer);
	} else {
		g_warning("logind %s: %s", actions[call->action].can_method, error->message);
	}
	call->available(call->action, available, call->data);
}

void
porter_power_query(GCancellable *cancellable, PorterPowerAvailableFunc func, gpointer data)
{
	g_autoptr(GError) error = NULL;
	GDBusConnection *bus = system_bus(&error);

	for (int i = 0; i < PORTER_POWER_N_ACTIONS; i++) {
		if (bus == NULL) {
			func(i, FALSE, data);
			continue;
		}
		Call *call = g_new0(Call, 1);
		*call = (Call){ .action = i, .available = func, .data = data };
		g_dbus_connection_call(bus, LOGIND_NAME, LOGIND_PATH, LOGIND_MANAGER,
		                       actions[i].can_method, NULL, G_VARIANT_TYPE("(s)"),
		                       G_DBUS_CALL_FLAGS_NONE, -1, cancellable, on_can_reply, call);
	}
	if (bus == NULL)
		g_warning("system bus: %s", error->message);
}

static void
on_request_reply(GObject *source, GAsyncResult *result, gpointer user_data)
{
	g_autofree Call *call = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
	if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;
	if (error != NULL)
		g_warning("logind %s: %s", actions[call->action].method, error->message);
	call->done(call->action, error, call->data);
}

void
porter_power_request(PorterPowerAction action, GCancellable *cancellable,
                     PorterPowerDoneFunc done, gpointer data)
{
	g_autoptr(GError) error = NULL;
	GDBusConnection *bus = system_bus(&error);
	if (bus == NULL) {
		done(action, error, data);
		return;
	}

	g_message("requesting %s", actions[action].method);
	Call *call = g_new0(Call, 1);
	*call = (Call){ .action = action, .done = done, .data = data };
	g_dbus_connection_call(bus, LOGIND_NAME, LOGIND_PATH, LOGIND_MANAGER, actions[action].method,
	                       g_variant_new("(b)", FALSE), NULL, G_DBUS_CALL_FLAGS_NONE, -1,
	                       cancellable, on_request_reply, call);
}
