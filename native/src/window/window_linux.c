#include "window.h"

#include "paint.h"
#include "window_runtime.h"
#include "window_layout.h"
#include "desktop/app_icon.h"

#if defined(__linux__)

#include <dlfcn.h>
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef void GtkWidget;
typedef void GdkPixbuf;
typedef struct GtkAllocation { int x, y, width, height; } GtkAllocation;
typedef struct GtkTextIterStorage { void *words[16]; } GtkTextIterStorage;
typedef struct GdkRGBA { double red, green, blue, alpha; } GdkRGBA;
typedef struct GdkEventButton {
    int type;
    void *window;
    signed char send_event;
    unsigned int time;
    double x, y;
    double *axes;
    unsigned int state;
    unsigned int button;
} GdkEventButton;

typedef struct GtkApi {
    void *gtk;
    void *gobject;
    void *glib;
    void *pixbuf;
    int (*init_check)(int *, char ***);
    GtkWidget *(*window_new)(int);
    void (*window_set_title)(void *, const char *);
    void (*window_set_default_size)(void *, int, int);
    void (*window_resize)(void *, int, int);
    void (*window_move)(void *, int, int);
    void (*window_set_resizable)(void *, int);
    void (*window_set_decorated)(void *, int);
    void (*window_set_keep_above)(void *, int);
    void (*window_set_accept_focus)(void *, int);
    void (*window_set_focus_on_map)(void *, int);
    void (*window_set_skip_taskbar_hint)(void *, int);
    void (*window_set_skip_pager_hint)(void *, int);
    void (*window_set_type_hint)(void *, int);
    void (*window_set_titlebar)(void *, void *);
    void (*window_begin_move_drag)(void *, int, int, int, unsigned int);
    void (*window_maximize)(void *);
    void (*window_unmaximize)(void *);
    void (*window_iconify)(void *);
    void (*window_deiconify)(void *);
    int (*window_has_toplevel_focus)(void *);
    void *(*widget_get_window)(void *);
    int (*widget_translate_coordinates)(void *, void *, int, int, int *, int *);
    unsigned int (*gdk_window_get_state)(void *);
    void (*window_get_frame_extents)(void *, GtkAllocation *);
    void *(*gesture_multi_press_new)(void *);
    void *(*gesture_drag_new)(void *);
    void (*gesture_group)(void *, void *);
    int (*gesture_set_state)(void *, int);
    void *(*gesture_get_last_event)(void *, void *);
    void *(*gesture_single_get_current_sequence)(void *);
    void (*event_controller_set_propagation_phase)(void *, int);
    int (*event_get_root_coords)(const void *, double *, double *);
    unsigned int (*event_get_time)(const void *);
    int (*drag_check_threshold)(void *, int, int, int, int);
    void (*window_set_position)(void *, int);
    void (*window_present)(void *);
    int (*window_set_icon_from_file)(void *, const char *, void **);
    void (*set_prgname)(const char *);
    void (*set_application_name)(const char *);
    const char *(*get_application_name)(void);
    void (*set_program_class)(const char *);
    GtkWidget *(*fixed_new)(void);
    GtkWidget *(*event_box_new)(void);
    GtkWidget *(*scrolled_window_new)(void *, void *);
    void (*scrolled_window_set_policy)(void *, int, int);
    void (*container_add)(void *, void *);
    void (*fixed_put)(void *, void *, int, int);
    void (*fixed_move)(void *, void *, int, int);
    GtkWidget *(*label_new)(const char *);
    void (*label_set_markup)(void *, const char *);
    void (*label_set_line_wrap)(void *, int);
    void (*label_set_justify)(void *, int);
    GtkWidget *(*button_new_with_label)(const char *);
    void (*button_set_label)(void *, const char *);
    GtkWidget *(*entry_new)(void);
    void (*entry_set_placeholder_text)(void *, const char *);
    void (*entry_set_max_length)(void *, int);
    void (*entry_set_alignment)(void *, float);
    const char *(*entry_get_text)(void *);
    void (*entry_set_text)(void *, const char *);
    GtkWidget *(*combo_box_text_new)(void);
    void (*combo_box_text_append_text)(void *, const char *);
    char *(*combo_box_text_get_active_text)(void *);
    void (*combo_box_set_active)(void *, int);
    void (*widget_grab_focus)(void *);
    int (*editable_get_position)(void *);
    GtkWidget *(*text_view_new)(void);
    void *(*text_view_get_buffer)(void *);
    void (*text_view_set_wrap_mode)(void *, int);
    void (*text_buffer_set_text)(void *, const char *, int);
    void (*text_buffer_get_start_iter)(void *, void *);
    void (*text_buffer_get_end_iter)(void *, void *);
    char *(*text_buffer_get_text)(void *, const void *, const void *, int);
    void *(*text_buffer_get_insert)(void *);
    void (*text_buffer_get_iter_at_mark)(void *, void *, void *);
    int (*text_iter_get_offset)(const void *);
    GtkWidget *(*image_new_from_pixbuf)(void *);
    void (*image_set_from_pixbuf)(void *, void *);
    GtkWidget *(*file_chooser_button_new)(const char *, int);
    char *(*file_chooser_get_filename)(void *);
    void (*widget_set_size_request)(void *, int, int);
    void (*widget_show_all)(void *);
    void (*widget_set_visible)(void *, int);
    int (*widget_get_visible)(void *);
    void (*widget_set_no_show_all)(void *, int);
    void (*widget_set_opacity)(void *, double);
    void (*widget_destroy)(void *);
    int (*widget_get_scale_factor)(void *);
    int (*widget_get_allocated_width)(void *);
    int (*widget_get_allocated_height)(void *);
    void (*widget_queue_draw)(void *);
    void (*widget_set_name)(void *, const char *);
    void *(*widget_get_style_context)(void *);
    void (*render_background)(void *, void *, double, double, double, double);
    void (*widget_override_background_color)(void *, unsigned int,
                                              const GdkRGBA *);
    void (*widget_override_color)(void *, unsigned int, const GdkRGBA *);
    void (*main_loop)(void);
    void (*main_quit)(void);
    int (*events_pending)(void);
    int (*main_iteration_do)(int);
    void *(*css_provider_new)(void);
    int (*css_provider_load_from_data)(void *, const char *, long, void **);
    void (*style_context_add_provider)(void *, void *, unsigned int);
    GtkWidget *(*message_dialog_new)(void *, unsigned int, int, int,
                                     const char *, ...);
    int (*dialog_run)(void *);
    unsigned long (*signal_connect_data)(void *, const char *, void *, void *,
                                         void *, int);
    void (*signal_handler_disconnect)(void *, unsigned long);
    unsigned int (*timeout_add)(unsigned int, int (*)(void *), void *);
    int (*source_remove)(unsigned int);
    unsigned int (*idle_add)(int (*)(void *), void *);
    GdkPixbuf *(*pixbuf_new_from_file_at_scale)(const char *, int, int, int,
                                                void **);
    void (*object_unref)(void *);
    void *(*object_ref_sink)(void *);
    void (*g_free)(void *);
    void *(*screen_get_default)(void);
    int (*screen_get_width)(void *);
    int (*screen_get_height)(void *);
    int (*screen_get_n_monitors)(void *);
    int (*screen_get_primary_monitor)(void *);
    int (*screen_get_monitor_at_window)(void *, void *);
    void (*screen_get_monitor_geometry)(void *, int, GtkAllocation *);
    void (*screen_get_monitor_workarea)(void *, int, GtkAllocation *);
    int (*screen_get_monitor_scale_factor)(void *, int);
    double (*screen_get_resolution)(void *);
    /* Struts are X11-specific and are never sent to a Wayland display. */
    void *(*display_get_default)(void);
    size_t (*x11_display_get_type)(void);
    int (*type_check_instance_is_a)(void *, size_t);
    void *(*atom_intern)(const char *);
    void (*property_change)(void *, void *, void *, int, int,
                            const unsigned char *, int);
    void (*property_delete)(void *, void *);
    /* Optional GTK 3/XEmbed tray support; absence must not hide the window. */
    void *(*status_icon_new)(void);
    void (*status_icon_set_from_icon_name)(void *, const char *);
    void (*status_icon_set_from_pixbuf)(void *, void *);
    void (*status_icon_set_title)(void *, const char *);
    void (*status_icon_set_tooltip_text)(void *, const char *);
    void (*status_icon_set_visible)(void *, int);
    int (*status_icon_is_embedded)(void *);
    void (*status_icon_position_menu)(void *, int *, int *, int *, void *);
    GtkWidget *(*menu_new)(void);
    GtkWidget *(*menu_item_new_with_label)(const char *);
    void (*menu_shell_append)(void *, void *);
    void (*menu_popup)(void *, void *, void *,
                       void (*)(void *, int *, int *, int *, void *),
                       void *, unsigned int, unsigned int);
} GtkApi;

struct LinuxWindowState;
typedef struct LinuxWindowGroup {
    struct LinuxWindowState *windows;
    size_t count;
    size_t open;
    int running;
    struct LinuxWindowState *tray_owner;
} LinuxWindowGroup;

enum LinuxEdge { EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM, EDGE_NONE };

typedef struct LinuxControl {
    GtkWidget *widget;
    GtkWidget *input_widget;
    void *text_buffer;
    ZSharpUIElement *element;
    int is_image_input;
    int is_multiline;
    int placeholder_active;
    int filtering_input;
    int x, y, width, height;
    int laid_out;
    int hidden;
    int image_width;
    int image_height;
    void *css_provider;
    void *zss_provider;
    struct LinuxWindowState *state;
} LinuxControl;

typedef struct LinuxWindowState {
    GtkApi api;
    LinuxWindowGroup *group;
    ZSharpProgram *program;
    const char *project_root;
    char *icon_path;
    ZSharpWindowCallback callback;
    void *callback_data;
    GtkWidget *window;
    GtkWidget *scrolled;
    GtkWidget *fixed;
    pthread_t ui_thread;
    void *press;
    void *drag;
    int drag_pending, root_x, root_y;
    unsigned int drag_time, autoclose_id, layout_id;
    int client_width, client_height;
    LinuxControl *controls;
    size_t control_count;
    double scale;
    int monitor_number;
    enum LinuxEdge edge;
    int reserve, no_activate;
    unsigned long monitor_signal;
    unsigned int reflow_id;
    int layout_width;
    int layout_height;
    char callback_error[512];
    void *background_css;
    ZSharpWindowRuntime runtime;
    volatile int closing;
    volatile int pending_requests;
    void *tray_icon;
    GtkWidget *tray_menu;
    int in_tray;
    int restore_from_tray;
    int tray_pending;
} LinuxWindowState;

typedef struct LinuxPropertyRequest {
    LinuxWindowState *state;
    const char *path;
    ZSharpWindowValueType value_type;
    const char *text_value;
    ZSharpUIUnit unit;
    volatile int done;
    int result;
    char error[512];
} LinuxPropertyRequest;

typedef struct LinuxReadRequest {
    LinuxWindowState *state;
    const char *path;
    ZSharpWindowReadType value_type;
    char *text_value;
    volatile int done;
    int result;
    char error[512];
} LinuxReadRequest;

typedef struct LinuxQuitRequest {
    LinuxWindowState *state;
    unsigned int attempts;
    int owns_pending;
    volatile int done;
    int result;
    char error[512];
} LinuxQuitRequest;

static void linux_window_request_close(void *data);
static void linux_tray_dispose(LinuxWindowState *state);
static void linux_tray_show(void *icon, void *data);

static void *load_symbol(void *library, const char *name) {
    return library == NULL ? NULL : dlsym(library, name);
}

#define GTK_REQUIRED(api, field, library, name) do { \
    *(void **)(&(api)->field) = load_symbol((library), (name)); \
    if ((api)->field == NULL) return 0; \
} while (0)

static int gtk_api_load(GtkApi *api, char *error, size_t error_size) {
    memset(api, 0, sizeof(*api));
    api->gtk = dlopen("libgtk-3.so.0", RTLD_NOW | RTLD_LOCAL);
    api->gobject = dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    api->glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    api->pixbuf = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (api->gtk == NULL || api->gobject == NULL || api->glib == NULL) {
        snprintf(error, error_size,
                 "Linux window apps require the GTK 3 desktop runtime "
                 "(libgtk-3.so.0)");
        return 0;
    }
    GTK_REQUIRED(api, init_check, api->gtk, "gtk_init_check");
    GTK_REQUIRED(api, window_new, api->gtk, "gtk_window_new");
    GTK_REQUIRED(api, window_set_title, api->gtk, "gtk_window_set_title");
    GTK_REQUIRED(api, window_set_default_size, api->gtk,
                 "gtk_window_set_default_size");
    GTK_REQUIRED(api, window_resize, api->gtk, "gtk_window_resize");
    GTK_REQUIRED(api, window_move, api->gtk, "gtk_window_move");
    GTK_REQUIRED(api, window_set_resizable, api->gtk,
                 "gtk_window_set_resizable");
    GTK_REQUIRED(api, window_set_decorated, api->gtk, "gtk_window_set_decorated");
    GTK_REQUIRED(api, window_set_keep_above, api->gtk, "gtk_window_set_keep_above");
    GTK_REQUIRED(api, window_set_accept_focus, api->gtk, "gtk_window_set_accept_focus");
    GTK_REQUIRED(api, window_set_focus_on_map, api->gtk, "gtk_window_set_focus_on_map");
    GTK_REQUIRED(api, window_set_skip_taskbar_hint, api->gtk, "gtk_window_set_skip_taskbar_hint");
    GTK_REQUIRED(api, window_set_skip_pager_hint, api->gtk, "gtk_window_set_skip_pager_hint");
    GTK_REQUIRED(api, window_set_type_hint, api->gtk, "gtk_window_set_type_hint");
    GTK_REQUIRED(api, widget_get_visible, api->gtk, "gtk_widget_get_visible");
    GTK_REQUIRED(api, window_set_titlebar, api->gtk, "gtk_window_set_titlebar");
    GTK_REQUIRED(api, window_begin_move_drag, api->gtk, "gtk_window_begin_move_drag");
    GTK_REQUIRED(api, window_maximize, api->gtk, "gtk_window_maximize");
    GTK_REQUIRED(api, window_unmaximize, api->gtk, "gtk_window_unmaximize");
    GTK_REQUIRED(api, window_iconify, api->gtk, "gtk_window_iconify");
    GTK_REQUIRED(api, window_deiconify, api->gtk, "gtk_window_deiconify");
    GTK_REQUIRED(api, window_has_toplevel_focus, api->gtk, "gtk_window_has_toplevel_focus");
    GTK_REQUIRED(api, widget_get_window, api->gtk, "gtk_widget_get_window");
    GTK_REQUIRED(api, widget_translate_coordinates, api->gtk, "gtk_widget_translate_coordinates");
    GTK_REQUIRED(api, gdk_window_get_state, api->gtk, "gdk_window_get_state");
    GTK_REQUIRED(api, window_get_frame_extents, api->gtk, "gdk_window_get_frame_extents");
    GTK_REQUIRED(api, gesture_multi_press_new, api->gtk, "gtk_gesture_multi_press_new");
    GTK_REQUIRED(api, gesture_drag_new, api->gtk, "gtk_gesture_drag_new");
    GTK_REQUIRED(api, gesture_group, api->gtk, "gtk_gesture_group");
    GTK_REQUIRED(api, gesture_set_state, api->gtk, "gtk_gesture_set_state");
    GTK_REQUIRED(api, gesture_get_last_event, api->gtk, "gtk_gesture_get_last_event");
    GTK_REQUIRED(api, gesture_single_get_current_sequence, api->gtk,
                 "gtk_gesture_single_get_current_sequence");
    GTK_REQUIRED(api, event_controller_set_propagation_phase, api->gtk,
                 "gtk_event_controller_set_propagation_phase");
    GTK_REQUIRED(api, event_get_root_coords, api->gtk, "gdk_event_get_root_coords");
    GTK_REQUIRED(api, event_get_time, api->gtk, "gdk_event_get_time");
    GTK_REQUIRED(api, drag_check_threshold, api->gtk, "gtk_drag_check_threshold");
    GTK_REQUIRED(api, window_set_position, api->gtk,
                 "gtk_window_set_position");
    GTK_REQUIRED(api, fixed_new, api->gtk, "gtk_fixed_new");
    GTK_REQUIRED(api, event_box_new, api->gtk, "gtk_event_box_new");
    GTK_REQUIRED(api, scrolled_window_new, api->gtk,
                 "gtk_scrolled_window_new");
    GTK_REQUIRED(api, scrolled_window_set_policy, api->gtk,
                 "gtk_scrolled_window_set_policy");
    GTK_REQUIRED(api, container_add, api->gtk, "gtk_container_add");
    GTK_REQUIRED(api, fixed_put, api->gtk, "gtk_fixed_put");
    GTK_REQUIRED(api, fixed_move, api->gtk, "gtk_fixed_move");
    GTK_REQUIRED(api, label_new, api->gtk, "gtk_label_new");
    GTK_REQUIRED(api, label_set_markup, api->gtk, "gtk_label_set_markup");
    GTK_REQUIRED(api, label_set_line_wrap, api->gtk,
                 "gtk_label_set_line_wrap");
    GTK_REQUIRED(api, label_set_justify, api->gtk,
                 "gtk_label_set_justify");
    GTK_REQUIRED(api, button_new_with_label, api->gtk,
                 "gtk_button_new_with_label");
    GTK_REQUIRED(api, button_set_label, api->gtk, "gtk_button_set_label");
    GTK_REQUIRED(api, entry_new, api->gtk, "gtk_entry_new");
    GTK_REQUIRED(api, entry_set_placeholder_text, api->gtk,
                 "gtk_entry_set_placeholder_text");
    GTK_REQUIRED(api, entry_set_max_length, api->gtk,
                 "gtk_entry_set_max_length");
    GTK_REQUIRED(api, entry_set_alignment, api->gtk,
                 "gtk_entry_set_alignment");
    GTK_REQUIRED(api, entry_set_text, api->gtk, "gtk_entry_set_text");
    GTK_REQUIRED(api, widget_grab_focus, api->gtk, "gtk_widget_grab_focus");
    GTK_REQUIRED(api, entry_get_text, api->gtk, "gtk_entry_get_text");
    GTK_REQUIRED(api, combo_box_text_new, api->gtk,
                 "gtk_combo_box_text_new");
    GTK_REQUIRED(api, combo_box_text_append_text, api->gtk,
                 "gtk_combo_box_text_append_text");
    GTK_REQUIRED(api, combo_box_text_get_active_text, api->gtk,
                 "gtk_combo_box_text_get_active_text");
    GTK_REQUIRED(api, combo_box_set_active, api->gtk,
                 "gtk_combo_box_set_active");
    GTK_REQUIRED(api, editable_get_position, api->gtk,
                 "gtk_editable_get_position");
    GTK_REQUIRED(api, text_view_new, api->gtk, "gtk_text_view_new");
    GTK_REQUIRED(api, text_view_get_buffer, api->gtk,
                 "gtk_text_view_get_buffer");
    GTK_REQUIRED(api, text_view_set_wrap_mode, api->gtk,
                 "gtk_text_view_set_wrap_mode");
    GTK_REQUIRED(api, text_buffer_set_text, api->gtk,
                 "gtk_text_buffer_set_text");
    GTK_REQUIRED(api, text_buffer_get_start_iter, api->gtk,
                 "gtk_text_buffer_get_start_iter");
    GTK_REQUIRED(api, text_buffer_get_end_iter, api->gtk,
                 "gtk_text_buffer_get_end_iter");
    GTK_REQUIRED(api, text_buffer_get_text, api->gtk,
                 "gtk_text_buffer_get_text");
    GTK_REQUIRED(api, text_buffer_get_insert, api->gtk,
                 "gtk_text_buffer_get_insert");
    GTK_REQUIRED(api, text_buffer_get_iter_at_mark, api->gtk,
                 "gtk_text_buffer_get_iter_at_mark");
    GTK_REQUIRED(api, text_iter_get_offset, api->gtk,
                 "gtk_text_iter_get_offset");
    GTK_REQUIRED(api, image_new_from_pixbuf, api->gtk,
                 "gtk_image_new_from_pixbuf");
    GTK_REQUIRED(api, image_set_from_pixbuf, api->gtk,
                 "gtk_image_set_from_pixbuf");
    GTK_REQUIRED(api, file_chooser_button_new, api->gtk,
                 "gtk_file_chooser_button_new");
    GTK_REQUIRED(api, file_chooser_get_filename, api->gtk,
                 "gtk_file_chooser_get_filename");
    GTK_REQUIRED(api, widget_set_size_request, api->gtk,
                 "gtk_widget_set_size_request");
    GTK_REQUIRED(api, widget_show_all, api->gtk, "gtk_widget_show_all");
    GTK_REQUIRED(api, widget_set_visible, api->gtk, "gtk_widget_set_visible");
    GTK_REQUIRED(api, widget_set_no_show_all, api->gtk,
                 "gtk_widget_set_no_show_all");
    GTK_REQUIRED(api, widget_set_opacity, api->gtk, "gtk_widget_set_opacity");
    GTK_REQUIRED(api, widget_destroy, api->gtk, "gtk_widget_destroy");
    GTK_REQUIRED(api, widget_get_scale_factor, api->gtk,
                 "gtk_widget_get_scale_factor");
    GTK_REQUIRED(api, widget_get_allocated_width, api->gtk,
                 "gtk_widget_get_allocated_width");
    GTK_REQUIRED(api, widget_get_allocated_height, api->gtk,
                 "gtk_widget_get_allocated_height");
    GTK_REQUIRED(api, widget_queue_draw, api->gtk, "gtk_widget_queue_draw");
    GTK_REQUIRED(api, widget_set_name, api->gtk, "gtk_widget_set_name");
    GTK_REQUIRED(api, widget_get_style_context, api->gtk,
                 "gtk_widget_get_style_context");
    GTK_REQUIRED(api, render_background, api->gtk, "gtk_render_background");
    GTK_REQUIRED(api, main_loop, api->gtk, "gtk_main");
    GTK_REQUIRED(api, main_quit, api->gtk, "gtk_main_quit");
    GTK_REQUIRED(api, events_pending, api->gtk, "gtk_events_pending");
    GTK_REQUIRED(api, main_iteration_do, api->gtk, "gtk_main_iteration_do");
    GTK_REQUIRED(api, css_provider_new, api->gtk, "gtk_css_provider_new");
    GTK_REQUIRED(api, css_provider_load_from_data, api->gtk,
                 "gtk_css_provider_load_from_data");
    GTK_REQUIRED(api, style_context_add_provider, api->gtk,
                 "gtk_style_context_add_provider");
    GTK_REQUIRED(api, message_dialog_new, api->gtk,
                 "gtk_message_dialog_new");
    GTK_REQUIRED(api, dialog_run, api->gtk, "gtk_dialog_run");
    GTK_REQUIRED(api, signal_connect_data, api->gobject,
                 "g_signal_connect_data");
    GTK_REQUIRED(api, timeout_add, api->glib, "g_timeout_add");
    GTK_REQUIRED(api, source_remove, api->glib, "g_source_remove");
    GTK_REQUIRED(api, idle_add, api->glib, "g_idle_add");
    GTK_REQUIRED(api, g_free, api->glib, "g_free");
    *(void **)(&api->window_set_icon_from_file) =
        load_symbol(api->gtk, "gtk_window_set_icon_from_file");
    *(void **)(&api->set_prgname) =
        load_symbol(api->glib, "g_set_prgname");
    *(void **)(&api->set_application_name) =
        load_symbol(api->glib, "g_set_application_name");
    *(void **)(&api->get_application_name) =
        load_symbol(api->glib, "g_get_application_name");
    *(void **)(&api->set_program_class) =
        load_symbol(api->gtk, "gdk_set_program_class");
    *(void **)(&api->widget_override_background_color) =
        load_symbol(api->gtk, "gtk_widget_override_background_color");
    *(void **)(&api->widget_override_color) =
        load_symbol(api->gtk, "gtk_widget_override_color");
    GTK_REQUIRED(api, object_unref, api->gobject, "g_object_unref");
    if (api->pixbuf != NULL) {
        *(void **)(&api->pixbuf_new_from_file_at_scale) =
            load_symbol(api->pixbuf, "gdk_pixbuf_new_from_file_at_scale");
    }
    GTK_REQUIRED(api, signal_handler_disconnect, api->gobject, "g_signal_handler_disconnect");
    GTK_REQUIRED(api, screen_get_default, api->gtk, "gdk_screen_get_default");
    GTK_REQUIRED(api, screen_get_width, api->gtk, "gdk_screen_get_width");
    GTK_REQUIRED(api, screen_get_height, api->gtk, "gdk_screen_get_height");
    GTK_REQUIRED(api, screen_get_n_monitors, api->gtk, "gdk_screen_get_n_monitors");
    GTK_REQUIRED(api, screen_get_primary_monitor, api->gtk, "gdk_screen_get_primary_monitor");
    GTK_REQUIRED(api, screen_get_monitor_at_window, api->gtk, "gdk_screen_get_monitor_at_window");
    GTK_REQUIRED(api, screen_get_monitor_geometry, api->gtk, "gdk_screen_get_monitor_geometry");
    GTK_REQUIRED(api, screen_get_monitor_workarea, api->gtk, "gdk_screen_get_monitor_workarea");
    GTK_REQUIRED(api, screen_get_monitor_scale_factor, api->gtk, "gdk_screen_get_monitor_scale_factor");
    GTK_REQUIRED(api, screen_get_resolution, api->gtk, "gdk_screen_get_resolution");
    GTK_REQUIRED(api, display_get_default, api->gtk, "gdk_display_get_default");
    GTK_REQUIRED(api, type_check_instance_is_a, api->gobject, "g_type_check_instance_is_a");
    *(void **)(&api->x11_display_get_type) = load_symbol(api->gtk, "gdk_x11_display_get_type");
    GTK_REQUIRED(api, atom_intern, api->gtk, "gdk_atom_intern_static_string");
    GTK_REQUIRED(api, property_change, api->gtk, "gdk_property_change");
    GTK_REQUIRED(api, property_delete, api->gtk, "gdk_property_delete");
    *(void **)(&api->window_present) =
        load_symbol(api->gtk, "gtk_window_present");
    *(void **)(&api->object_ref_sink) =
        load_symbol(api->gobject, "g_object_ref_sink");
    *(void **)(&api->status_icon_new) =
        load_symbol(api->gtk, "gtk_status_icon_new");
    *(void **)(&api->status_icon_set_from_icon_name) =
        load_symbol(api->gtk, "gtk_status_icon_set_from_icon_name");
    *(void **)(&api->status_icon_set_from_pixbuf) =
        load_symbol(api->gtk, "gtk_status_icon_set_from_pixbuf");
    *(void **)(&api->status_icon_set_title) =
        load_symbol(api->gtk, "gtk_status_icon_set_title");
    *(void **)(&api->status_icon_set_tooltip_text) =
        load_symbol(api->gtk, "gtk_status_icon_set_tooltip_text");
    *(void **)(&api->status_icon_set_visible) =
        load_symbol(api->gtk, "gtk_status_icon_set_visible");
    *(void **)(&api->status_icon_is_embedded) =
        load_symbol(api->gtk, "gtk_status_icon_is_embedded");
    *(void **)(&api->status_icon_position_menu) =
        load_symbol(api->gtk, "gtk_status_icon_position_menu");
    *(void **)(&api->menu_new) = load_symbol(api->gtk, "gtk_menu_new");
    *(void **)(&api->menu_item_new_with_label) =
        load_symbol(api->gtk, "gtk_menu_item_new_with_label");
    *(void **)(&api->menu_shell_append) =
        load_symbol(api->gtk, "gtk_menu_shell_append");
    *(void **)(&api->menu_popup) = load_symbol(api->gtk, "gtk_menu_popup");
    return 1;
}

static void gtk_api_close(GtkApi *api) {
    if (api->pixbuf != NULL) dlclose(api->pixbuf);
    if (api->glib != NULL) dlclose(api->glib);
    if (api->gobject != NULL) dlclose(api->gobject);
    if (api->gtk != NULL) dlclose(api->gtk);
    memset(api, 0, sizeof(*api));
}

static void gtk_application_identity(GtkApi *api, const char *project_id,
                                      const char *title) {
    static int application_name_chosen;
    char *id = zsharp_app_desktop_id(project_id);
    if (id == NULL) return;
    /* These must precede GTK initialization/window creation. GTK uses the
     * program name for non-GtkApplication Wayland app IDs; X11 uses the GDK
     * program class. Both match the registered .desktop entry. */
    if (api->set_prgname != NULL) api->set_prgname(id);
    if (api->set_program_class != NULL) api->set_program_class(id);
    if (!application_name_chosen && api->set_application_name != NULL) {
        const char *current = api->get_application_name == NULL ? NULL
            : api->get_application_name();
        if (current == NULL || strcmp(current, id) == 0) {
            api->set_application_name(title == NULL || title[0] == '\0'
                ? "Z# application" : title);
            application_name_chosen = 1;
        }
    }
    free(id);
}

static void gtk_application_window_class(GtkApi *api, const char *project_id) {
    char *id;
    if (api->set_program_class == NULL) return;
    id = zsharp_app_desktop_id(project_id);
    if (id != NULL) {
        /* GTK initialization may capitalize the program class. Restore the
         * exact desktop ID before creating the first native window. */
        api->set_program_class(id);
        free(id);
    }
}

static char *gtk_application_icon(GtkApi *api, GtkWidget *window,
                                  const char *project_root,
                                  const char *project_id,
                                  const char *legacy_icon) {
    char ignored[512] = {0};
    char *path = zsharp_app_icon_for_window(project_root, project_id,
                                            legacy_icon, ignored,
                                            sizeof(ignored));
    if (path != NULL && api->window_set_icon_from_file != NULL &&
        !api->window_set_icon_from_file(window, path, NULL)) {
        free(path);
        path = zsharp_app_icon_default_path(ignored, sizeof(ignored));
        if (path != NULL)
            api->window_set_icon_from_file(window, path, NULL);
    }
    return path;
}

static void linux_tray_update_icon(LinuxWindowState *state) {
    GtkApi *api = &state->api;
    GdkPixbuf *image;
    if (state->tray_icon == NULL || state->icon_path == NULL ||
        api->status_icon_set_from_pixbuf == NULL ||
        api->pixbuf_new_from_file_at_scale == NULL ||
        api->object_unref == NULL) return;
    image = api->pixbuf_new_from_file_at_scale(state->icon_path,
                                               24, 24, 1, NULL);
    if (image != NULL) {
        api->status_icon_set_from_pixbuf(state->tray_icon, image);
        api->object_unref(image);
    }
}

static ZSharpUIProperty *property(ZSharpUIElement *element, const char *name) {
    size_t index;
    for (index = 0; index < element->property_count; index++)
        if (strcmp(element->properties[index].name, name) == 0)
            return &element->properties[index];
    return NULL;
}

static ZSharpUIElement *design_element(ZSharpWindow *window) {
    size_t index;
    for (index = 0; index < window->element_count; index++)
        if (window->elements[index].type == ZUI_DESIGN)
            return &window->elements[index];
    return NULL;
}

static int status_property(ZSharpUIElement *element, const char *name,
                           int fallback) {
    ZSharpUIProperty *value = property(element, name);
    return value == NULL ? fallback : value->status_value;
}

static char *path_join(const char *root, const char *relative) {
    size_t a = strlen(root), b = strlen(relative);
    if (relative[0] == '/') return zsharp_copy_text(relative, b);
    int slash = a != 0 && root[a - 1] != '/';
    char *result = (char *)malloc(a + (size_t)slash + b + 1);
    if (result == NULL) return NULL;
    memcpy(result, root, a);
    if (slash) result[a++] = '/';
    memcpy(result + a, relative, b + 1);
    return result;
}

static int hex_digit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static int parse_rgba(const char *text, GdkRGBA *color) {
    uint32_t rgb; unsigned char alpha;
    if (!zsharp_color_parse(text,&rgb,&alpha)) return 0;
    color->red = ((rgb >> 16) & 255) / 255.0;
    color->green = ((rgb >> 8) & 255) / 255.0;
    color->blue = (rgb & 255) / 255.0;
    color->alpha = alpha / 255.0;
    return 1;
}

static char *paint_css(const char *selector_text, const char *paint_text,
                       char *error, size_t error_size) {
    ZSharpPaint paint;
    const char *property_name;
    size_t length;
    size_t index;
    char *css;
    char *cursor;
    memset(&paint, 0, sizeof(paint));
    if (!zsharp_paint_parse(paint_text, &paint, error, error_size)) return NULL;
    property_name = paint.kind == ZSHARP_PAINT_SOLID
        ? "background-color:" : "background-image:";
    length = strlen(selector_text) + strlen(property_name) + 160 +
             paint.color_count * 40;
    css = (char *)malloc(length);
    if (css == NULL) {
        zsharp_paint_free(&paint);
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    cursor = css;
    cursor += sprintf(cursor, "%s{%s", selector_text, property_name);
    if (paint.kind == ZSHARP_PAINT_SOLID) {
        cursor += sprintf(cursor, "rgba(%u,%u,%u,%.6g)",
            (paint.colors[0] >> 16) & 255, (paint.colors[0] >> 8) & 255,
            paint.colors[0] & 255, zsharp_paint_alpha_sample(&paint, 0) / 255.0);
    } else if (paint.kind == ZSHARP_PAINT_LINEAR) {
        cursor += sprintf(cursor, "linear-gradient(%.12gdeg", paint.degrees);
        for (index = 0; index < paint.color_count; index++)
            cursor += sprintf(cursor, ",#%06X", (unsigned)paint.colors[index]);
        *cursor++ = ')';
    } else {
        double radians = paint.degrees * 3.14159265358979323846 / 180.0;
        double x = 0.5 + sin(radians) * 0.2;
        double y = 0.5 - cos(radians) * 0.2;
        cursor += sprintf(cursor,
            "-gtk-gradient(radial,%.6g %.6g,0,center center,1",
            x, y);
        for (index = 0; index < paint.color_count; index++) {
            if (index == 0)
                cursor += sprintf(cursor, ",from(#%06X)",
                                  (unsigned)paint.colors[index]);
            else if (index + 1 == paint.color_count)
                cursor += sprintf(cursor, ",to(#%06X)",
                                  (unsigned)paint.colors[index]);
            else
                cursor += sprintf(cursor, ",color-stop(%.12g,#%06X)",
                    (double)index / (double)(paint.color_count - 1),
                    (unsigned)paint.colors[index]);
        }
        *cursor++ = ')';
    }
    strcpy(cursor, ";}");
    zsharp_paint_free(&paint);
    return css;
}

/* GtkFixed arranges its children but does not paint its CSS background. */
static int draw_fixed_background(GtkWidget *widget, void *cr, void *data) {
    GtkApi *api = data;
    api->render_background(api->widget_get_style_context(widget), cr, 0, 0,
                           api->widget_get_allocated_width(widget),
                           api->widget_get_allocated_height(widget));
    return 0;
}

static int apply_css(LinuxWindowState *state, GtkWidget *widget,
                     void **provider_slot, const char *selector_text,
                     const char *paint_text, char *error, size_t error_size) {
    char *css = paint_css(selector_text, paint_text, error, error_size);
    void *provider;
    if (css == NULL) return 0;
    provider = *provider_slot;
    if (provider == NULL) {
        provider = state->api.css_provider_new();
        if (provider == NULL) {
            free(css);
            snprintf(error, error_size, "could not create GTK gradient style");
            return 0;
        }
        state->api.style_context_add_provider(
            state->api.widget_get_style_context(widget), provider, 800u);
        *provider_slot = provider;
    }
    if (!state->api.css_provider_load_from_data(provider, css, -1, NULL)) {
        free(css);
        snprintf(error, error_size, "GTK could not load the window gradient");
        return 0;
    }
    free(css);
    state->api.widget_queue_draw(widget);
    return 1;
}

static int pixels(const ZSharpUIProperty *value, double scale, int fallback) {
    double parsed;
    if (value == NULL || value->text_value == NULL) return fallback;
    parsed = strtod(value->text_value, NULL);
    if (value->unit == ZUI_UNIT_ZU) parsed *= 4.0 * scale;
    return (int)(parsed < 0.0 ? parsed - 0.5 : parsed + 0.5);
}

/* GTK uses logical pixels for both monitor bounds and window placement.
 * Only X11's root-relative EWMH properties below use device pixels. */
typedef struct LinuxMonitor {
    int number, count, scale, dpi;
    GtkAllocation bounds, work;
} LinuxMonitor;

static LinuxMonitor linux_monitor(LinuxWindowState *state, int use_current) {
    GtkApi *api = &state->api;
    void *screen = api->screen_get_default();
    int count = api->screen_get_n_monitors(screen);
    int primary = api->screen_get_primary_monitor(screen);
    int requested = state->monitor_number;
    LinuxMonitor info = {0};
    if (count < 1) {
        info.number = info.count = info.scale = 1;
        info.dpi = 96;
        info.work = info.bounds = (GtkAllocation){0, 0, 1920, 1080};
        return info;
    }
    if (primary < 0 || primary >= count) primary = 0;
    /* Number 1 is always primary. The rest retain GDK enumeration order. */
    int index = primary;
    if (requested >= 2 && requested <= count) {
        index = requested - 2;
        if (index >= primary) ++index;
    }
    if (use_current && api->widget_get_visible(state->window)) {
        void *surface = api->widget_get_window(state->window);
        if (surface) {
            int current = api->screen_get_monitor_at_window(screen, surface);
            if (current >= 0 && current < count) index = current;
        }
    }
    info.number = index == primary ? 1 : index + (index < primary ? 2 : 1);
    info.count = count;
    api->screen_get_monitor_geometry(screen, index, &info.bounds);
    api->screen_get_monitor_workarea(screen, index, &info.work);
    info.scale = api->screen_get_monitor_scale_factor(screen, index);
    if (info.scale < 1) info.scale = 1;
    double resolution = api->screen_get_resolution(screen);
    info.dpi = (int)((resolution > 0.0 ? resolution : 96.0) * info.scale + 0.5);
    return info;
}

static int linux_monitor_query(LinuxWindowState *state, const char *op, int *status) {
    LinuxMonitor info = linux_monitor(state, 1);
    if (!strcmp(op, "monitor")) *status = info.number;
    else if (!strcmp(op, "monitorCount")) *status = info.count;
    else if (!strcmp(op, "dpi")) *status = info.dpi;
    else if (!strcmp(op, "monitorX")) *status = info.bounds.x;
    else if (!strcmp(op, "monitorY")) *status = info.bounds.y;
    else if (!strcmp(op, "monitorWidth")) *status = info.bounds.width;
    else if (!strcmp(op, "monitorHeight")) *status = info.bounds.height;
    else if (!strcmp(op, "workX")) *status = info.work.x;
    else if (!strcmp(op, "workY")) *status = info.work.y;
    else if (!strcmp(op, "workWidth")) *status = info.work.width;
    else if (!strcmp(op, "workHeight")) *status = info.work.height;
    else return 0;
    return 1;
}

static void linux_set_panel_hints(LinuxWindowState *state, ZSharpUIElement *design) {
    GtkApi *api = &state->api;
    GtkWidget *window = state->window;
    ZSharpUIProperty *edge = property(design, "edge");
    state->edge = EDGE_NONE;
    if (edge && edge->text_value) {
        const char *names[] = {"left", "right", "top", "bottom"};
        for (int i = EDGE_LEFT; i < EDGE_NONE; ++i)
            if (!strcmp(edge->text_value, names[i])) state->edge = (enum LinuxEdge)i;
    }
    state->monitor_number = pixels(property(design, "monitor"), 1.0, 1);
    state->reserve = state->edge != EDGE_NONE && status_property(design, "reserveWorkArea", 0);
    state->no_activate = status_property(design, "noActivate", 0);
    int taskbar = status_property(design, "showInTaskbar", 1);
    int switcher = status_property(design, "showInAltTab", 1);
    if (state->edge != EDGE_NONE && !taskbar && !switcher)
        api->window_set_type_hint(window, 6 /* GDK_WINDOW_TYPE_HINT_DOCK */);
    if (state->reserve && (!api->x11_display_get_type ||
        !api->type_check_instance_is_a(api->display_get_default(), api->x11_display_get_type()))) {
        fprintf(stderr, "runtime warning: reserveWorkArea requires an X11 desktop supporting EWMH struts\n");
        state->reserve = 0;
    }
    if (status_property(design, "alwaysOnTop", 0)) api->window_set_keep_above(window, 1);
    if (state->no_activate) {
        api->window_set_focus_on_map(window, 0);
        api->window_set_accept_focus(window, 0);
    }
    if (!taskbar) api->window_set_skip_taskbar_hint(window, 1);
    /* Window managers decide which switchers honor the pager hint. */
    if (!switcher) api->window_set_skip_pager_hint(window, 1);
}

static void linux_update_strut(LinuxWindowState *state, int visible) {
    if (!state->reserve || !state->window) return;
    GtkApi *api = &state->api;
    void *surface = api->widget_get_window(state->window);
    if (!surface) return;
    void *partial = api->atom_intern("_NET_WM_STRUT_PARTIAL");
    void *strut = api->atom_intern("_NET_WM_STRUT");
    if (visible) {
        GtkAllocation rect;
        api->window_get_frame_extents(surface, &rect);
        void *screen = api->screen_get_default();
        int width = api->screen_get_width(screen);
        int height = api->screen_get_height(screen);
        int vertical = state->edge == EDGE_LEFT || state->edge == EDGE_RIGHT;
        int length = vertical ? height : width;
        int start = vertical ? rect.y : rect.x;
        int end = start + (vertical ? rect.height : rect.width);
        int depth = state->edge == EDGE_LEFT ? rect.x + rect.width :
                    state->edge == EDGE_RIGHT ? width - rect.x :
                    state->edge == EDGE_TOP ? rect.y + rect.height : height - rect.y;
        if (start < 0) start = 0;
        if (end > length) end = length;
        /* A strut reaches inward from a root edge. Never carve through
         * a neighboring monitor to reserve a panel on an internal seam. */
        LinuxMonitor monitor = linux_monitor(state, 0);
        GtkAllocation bounds = monitor.bounds;
        int outer = state->edge == EDGE_LEFT ? bounds.x == 0 :
                    state->edge == EDGE_RIGHT ? bounds.x + bounds.width == width :
                    state->edge == EDGE_TOP ? bounds.y == 0 :
                    bounds.y + bounds.height == height;
        if (outer && start < end && depth > 0 &&
            depth < (vertical ? bounds.width : bounds.height)) {
            /* GDK's format 32 uses gulong even on 64-bit Xlib. */
            unsigned long values[12] = {0};
            values[state->edge] = (unsigned long)depth * monitor.scale;
            values[4 + 2 * state->edge] = (unsigned long)start * monitor.scale;
            values[5 + 2 * state->edge] = (unsigned long)end * monitor.scale - 1;
            void *cardinal = api->atom_intern("CARDINAL");
            api->property_change(surface, partial, cardinal, 32, 0,
                                 (const unsigned char *)values, 12);
            if (start == 0 && end == length)
                api->property_change(surface, strut, cardinal, 32, 0,
                                     (const unsigned char *)values, 4);
            else api->property_delete(surface, strut);
            return;
        }
    }
    api->property_delete(surface, partial);
    api->property_delete(surface, strut);
}

static int append_css(char **cursor, size_t *remaining,
                      const char *format, ...) {
    va_list arguments;
    int written;
    va_start(arguments, format);
    written = vsnprintf(*cursor, *remaining, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t)written >= *remaining) return 0;
    *cursor += written;
    *remaining -= (size_t)written;
    return 1;
}

static int append_measurement_css(char **cursor, size_t *remaining,
                                  const char *css_name,
                                  const ZSharpUIProperty *value,
                                  double scale) {
    if (value == NULL) return 1;
    return append_css(cursor, remaining, "%s:%dpx;", css_name,
                      pixels(value, scale, 0));
}

static int apply_element_zss(LinuxWindowState *state, LinuxControl *control,
                             char *error, size_t error_size) {
    ZSharpUIElement *element = control->element;
    GtkWidget *target = control->is_multiline && control->input_widget != NULL
        ? control->input_widget : control->widget;
    const char *selector = element->type == ZUI_TEXT ? "label" :
        element->type == ZUI_BUTTON ? "button" :
        element->type == ZUI_DROPDOWN ? "combobox" :
        element->type == ZUI_TEXT_INPUT
            ? (control->is_multiline ? "textview" : "entry") : "*";
    ZSharpUIProperty *background = property(
        element, element->type == ZUI_BUTTON ? "buttonColor" :
                                               "backgroundColor");
    ZSharpUIProperty *color = property(
        element, element->type == ZUI_TEXT ? "color" : "textColor");
    ZSharpUIProperty *border_width = property(element, "borderWidth");
    ZSharpUIProperty *border_color = property(element, "borderColor");
    ZSharpUIProperty *border_radius = property(element, "borderRadius");
    ZSharpUIProperty *family = property(element, "fontFamily");
    ZSharpUIProperty *font_size = property(element, "fontSize");
    ZSharpUIProperty *weight = property(element, "fontWeight");
    ZSharpUIProperty *padding = property(element, "padding");
    ZSharpUIProperty *padding_left = property(element, "paddingLeft");
    ZSharpUIProperty *padding_right = property(element, "paddingRight");
    ZSharpUIProperty *padding_top = property(element, "paddingTop");
    ZSharpUIProperty *padding_bottom = property(element, "paddingBottom");
    ZSharpUIProperty *caret = property(element, "caretColor");
    ZSharpUIProperty *selection_background = property(
        element, "selectionBackground");
    ZSharpUIProperty *selection_color = property(element, "selectionColor");
    ZSharpUIProperty *hover_background = property(
        element, element->type == ZUI_BUTTON ? "hoverButtonColor" :
                                               "hoverBackgroundColor");
    ZSharpUIProperty *hover_color = property(
        element, element->type == ZUI_TEXT ? "hoverColor" :
                                             "hoverTextColor");
    ZSharpUIProperty *hover_border = property(element, "hoverBorderColor");
    ZSharpUIProperty *focus_border = property(element, "focusBorderColor");
    size_t capacity = 8192;
    size_t index;
    char *css;
    char *write;
    size_t remaining;
    int has_style = 0;
    for (index = 0; index < element->property_count; index++)
        if (element->properties[index].text_value != NULL)
            capacity += strlen(element->properties[index].text_value) * 4;
    css = (char *)malloc(capacity);
    if (css == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    write = css;
    remaining = capacity;
    if (!append_css(&write, &remaining, "%s{", selector)) goto too_large;
    if (background != NULL && !zsharp_paint_is_gradient_text(background->text_value)) {
        if (element->type == ZUI_BUTTON &&
            !append_css(&write, &remaining, "background-image:none;text-shadow:none;box-shadow:none;"))
            goto too_large;
        if (!append_css(&write, &remaining, "background-color:%s;",
                        background->text_value)) goto too_large;
        has_style = 1;
    }
    if (color != NULL) {
        if (!append_css(&write, &remaining, "color:%s;", color->text_value))
            goto too_large;
        has_style = 1;
    }
    if (border_width != NULL) {
        if (!append_measurement_css(&write, &remaining, "border-width",
                                    border_width, state->scale) ||
            !append_css(&write, &remaining, "border-style:solid;"))
            goto too_large;
        has_style = 1;
    }
    if (border_color != NULL) {
        if (!append_css(&write, &remaining, "border-color:%s;",
                        border_color->text_value)) goto too_large;
        has_style = 1;
    }
    if (border_radius != NULL) {
        if (!append_measurement_css(&write, &remaining, "border-radius",
                                    border_radius, state->scale))
            goto too_large;
        has_style = 1;
    }
    if (family != NULL) {
        if (!append_css(&write, &remaining, "font-family:%s;",
                        family->text_value)) goto too_large;
        has_style = 1;
    }
    if (font_size != NULL) {
        if (!append_measurement_css(&write, &remaining, "font-size",
                                    font_size, state->scale)) goto too_large;
        has_style = 1;
    }
    if (weight != NULL) {
        if (!append_css(&write, &remaining, "font-weight:%s;",
                        weight->text_value)) goto too_large;
        has_style = 1;
    }
    if (padding != NULL) {
        if (!append_measurement_css(&write, &remaining, "padding", padding,
                                    state->scale)) goto too_large;
        has_style = 1;
    }
    if (padding_left != NULL || padding_right != NULL ||
        padding_top != NULL || padding_bottom != NULL) {
        if (!append_measurement_css(&write, &remaining, "padding-left",
                                    padding_left, state->scale) ||
            !append_measurement_css(&write, &remaining, "padding-right",
                                    padding_right, state->scale) ||
            !append_measurement_css(&write, &remaining, "padding-top",
                                    padding_top, state->scale) ||
            !append_measurement_css(&write, &remaining, "padding-bottom",
                                    padding_bottom, state->scale))
            goto too_large;
        has_style = 1;
    }
    if (caret != NULL) {
        if (!append_css(&write, &remaining, "caret-color:%s;",
                        caret->text_value)) goto too_large;
        has_style = 1;
    }
    if (property(element, "outline") != NULL) {
        if (!append_css(&write, &remaining, "outline-style:none;"))
            goto too_large;
        has_style = 1;
    }
    if(property(element,"transition")!=NULL) {
        if(!append_css(&write,&remaining,"transition:%s;",property(element,"transition")->text_value))goto too_large;
        has_style=1;
    }
    if(property(element,"opacity")!=NULL) {
        if(!append_css(&write,&remaining,"opacity:%s;",property(element,"opacity")->text_value))goto too_large;
        has_style=1;
    }
    if (!append_css(&write, &remaining, "}")) goto too_large;
    if (hover_background != NULL || hover_color != NULL ||
        hover_border != NULL || property(element,"hoverOpacity")!=NULL) {
        if (!append_css(&write, &remaining, "%s:hover{", selector))
            goto too_large;
        if (hover_background != NULL && !zsharp_paint_is_gradient_text(hover_background->text_value) &&
            !append_css(&write, &remaining, "background-color:%s;",
                        hover_background->text_value)) goto too_large;
        if (hover_color != NULL &&
            !append_css(&write, &remaining, "color:%s;",
                        hover_color->text_value)) goto too_large;
        if (hover_border != NULL &&
            !append_css(&write, &remaining, "border-color:%s;",
                        hover_border->text_value)) goto too_large;
        if(property(element,"hoverOpacity")!=NULL && !append_css(&write,&remaining,"opacity:%s;",
            property(element,"hoverOpacity")->text_value))goto too_large;
        if (!append_css(&write, &remaining, "}")) goto too_large;
        has_style = 1;
    }
    if (focus_border != NULL || property(element,"focusButtonColor")!=NULL ||
        property(element,"focusTextColor")!=NULL || property(element,"focusOpacity")!=NULL) {
        if(!append_css(&write,&remaining,"%s:focus{",selector))goto too_large;
        if(focus_border && !append_css(&write,&remaining,"border-color:%s;",focus_border->text_value))goto too_large;
        if(property(element,"focusButtonColor") && !append_css(&write,&remaining,"background-color:%s;",
            property(element,"focusButtonColor")->text_value))goto too_large;
        if(property(element,"focusTextColor") && !append_css(&write,&remaining,"color:%s;",
            property(element,"focusTextColor")->text_value))goto too_large;
        if(property(element,"focusOpacity") && !append_css(&write,&remaining,"opacity:%s;",
            property(element,"focusOpacity")->text_value))goto too_large;
        if(!append_css(&write,&remaining,"}"))goto too_large;
        has_style = 1;
    }
    if (selection_background != NULL || selection_color != NULL) {
        if (!append_css(&write, &remaining, "%s selection{", selector))
            goto too_large;
        if (selection_background != NULL &&
            !append_css(&write, &remaining, "background-color:%s;",
                        selection_background->text_value)) goto too_large;
        if (selection_color != NULL &&
            !append_css(&write, &remaining, "color:%s;",
                        selection_color->text_value)) goto too_large;
        if (!append_css(&write, &remaining, "}")) goto too_large;
        has_style = 1;
    }
    if (has_style) {
        control->zss_provider = state->api.css_provider_new();
        if (control->zss_provider == NULL ||
            !state->api.css_provider_load_from_data(control->zss_provider,
                                                     css, -1, NULL)) {
            free(css);
            snprintf(error, error_size,
                     "GTK could not apply ZSS to '%s'", element->name);
            return 0;
        }
        state->api.style_context_add_provider(
            state->api.widget_get_style_context(target),
            control->zss_provider, 850u);
    }
    free(css);
    return 1;
too_large:
    free(css);
    snprintf(error, error_size, "ZSS for '%s' is too large", element->name);
    return 0;
}

static void default_size(const ZSharpUIElement *element, int *width,
                         int *height) {
    *width = 200;
    *height = 32;
    if (element->type == ZUI_TEXT) {
        *width = 400;
        *height = element->variant != NULL &&
                  strcmp(element->variant, "title") == 0 ? 64 : 44;
    }
}

static void update_contents(LinuxWindowState *state, LinuxControl *control,
                            const char *text) {
    ZSharpUIProperty *contents = property(control->element, "contents");
    char *copy;
    (void)state;
    if (contents == NULL || text == NULL) return;
    copy = zsharp_copy_text(text, strlen(text));
    if (copy == NULL) return;
    free(contents->text_value);
    contents->text_value = copy;
}

static void show_callback_error(LinuxWindowState *state, const char *message) {
    GtkWidget *dialog = state->api.message_dialog_new(
        state->window, 1u, 3, 2, "%s", message);
    if (dialog == NULL) return;
    state->api.dialog_run(dialog);
    state->api.widget_destroy(dialog);
}

static void run_target(LinuxWindowState *state, LinuxControl *control,
                       const char *name) {
    ZSharpUIProperty *target = property(control->element, name);
    if (target == NULL || target->text_value == NULL ||
        target->text_value[0] == '\0') return;
    state->callback_error[0] = '\0';
    if (!state->callback(state->callback_data, target->text_value,
                         &state->runtime,
                         state->callback_error,
                         sizeof(state->callback_error)))
        show_callback_error(state, state->callback_error[0] == '\0'
                                   ? "The Z# callback failed."
                                   : state->callback_error);
}

static void window_destroyed(GtkWidget *widget, void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    (void)widget;
    __atomic_store_n(&state->closing, 1, __ATOMIC_RELEASE);
    if (state->monitor_signal) {
        state->api.signal_handler_disconnect(state->api.screen_get_default(), state->monitor_signal);
        state->monitor_signal = 0;
    }
    if (state->reflow_id) {
        state->api.source_remove(state->reflow_id);
        state->reflow_id = 0;
    }
    if (state->autoclose_id) {
        state->api.source_remove(state->autoclose_id);
        state->autoclose_id = 0;
    }
    if (state->layout_id) {
        state->api.source_remove(state->layout_id);
        state->layout_id = 0;
    }
    if (state->press) state->api.object_unref(state->press);
    if (state->drag) state->api.object_unref(state->drag);
    state->press = state->drag = NULL;
    state->window = NULL;
    LinuxWindowGroup *group = state->group;
    if (state->in_tray && group->running) linux_tray_show(NULL, state);
    linux_tray_dispose(state);
    if (--group->open == 0 && group->running) state->api.main_quit();
}

/* GTK and GDK window handles must only be accessed by their owning thread.
 * Read the WM's actual state, including changes made outside the app. */
static int linux_command_ui(LinuxWindowState *state, const char *op, int *status) {
    enum { ICONIFIED = 1 << 1, MAXIMIZED = 1 << 2 };
    GtkApi *api = &state->api;
    void *window = state->window;
    if (!window || __atomic_load_n(&state->closing, __ATOMIC_ACQUIRE)) return 0;
    void *surface = api->widget_get_window(window);
    unsigned int flags = surface ? api->gdk_window_get_state(surface) : 0;
    *status = 0;
    if (!strcmp(op, "isVisible"))
        *status = api->widget_get_visible(window) != 0;
    else if (!strcmp(op, "show") || !strcmp(op, "hide")) {
        int show = !strcmp(op, "show");
        if (state->group->tray_owner && state->group->tray_owner->in_tray)
            state->restore_from_tray = show;
        else api->widget_set_visible(window, show);
    } else if (!strcmp(op, "isFocused"))
        *status = api->window_has_toplevel_focus(window) != 0;
    else if (!strcmp(op, "isMaximized"))
        *status = (flags & (MAXIMIZED | ICONIFIED)) == MAXIMIZED;
    else if (!strcmp(op, "isMinimized"))
        *status = (flags & ICONIFIED) != 0;
    else if (!strcmp(op, "close"))
        api->widget_destroy(window);
    else if (!strcmp(op, "minimize"))
        api->window_iconify(window);
    else if (!strcmp(op, "restore")) {
        if (flags & ICONIFIED) api->window_deiconify(window);
        else api->window_unmaximize(window);
    } else if (!strcmp(op, "maximize") || !strcmp(op, "toggleMaximize")) {
        if (!status_property(design_element(&state->program->window), "scalable", 1)) return 1;
        if (flags & ICONIFIED) api->window_deiconify(window);
        if (!strcmp(op, "toggleMaximize") && (flags & (MAXIMIZED | ICONIFIED)) == MAXIMIZED)
            api->window_unmaximize(window);
        else api->window_maximize(window);
    } else return linux_monitor_query(state, op, status);
    return 1;
}

typedef struct LinuxCommandRequest {
    LinuxWindowState *state;
    const char *operation;
    int status, result, done;
} LinuxCommandRequest;

static int linux_apply_command(void *data) {
    LinuxCommandRequest *request = data;
    LinuxWindowState *state = request->state;
    request->result = linux_command_ui(state, request->operation, &request->status);
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static int linux_window_command(void *data, const char *op, int *status,
                                char *error, size_t error_size) {
    LinuxWindowState *state = data;
    if (pthread_equal(state->ui_thread, pthread_self())) {
        if (linux_command_ui(state, op, status)) return 1;
    } else {
        LinuxCommandRequest request = {state, op, 0, 0, 0};
        __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        if (!__atomic_load_n(&state->closing, __ATOMIC_ACQUIRE) &&
            state->api.idle_add(linux_apply_command, &request)) {
            const struct timespec pause = {0, 1000000L};
            while (!__atomic_load_n(&request.done, __ATOMIC_ACQUIRE)) nanosleep(&pause, NULL);
            *status = request.status;
            if (request.result) return 1;
        } else __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    }
    snprintf(error, error_size, "Window.%s failed or the window is closing", op);
    return 0;
}

/* GtkFixed and labels have no input surface. Capture on the scroller and
 * translate the press into the document even when it is scrolled. */
static void linux_frame_press(void *gesture, int count, double vx, double vy, void *data) {
    LinuxWindowState *state = data;
    GtkApi *api = &state->api;
    int x, y;
    state->drag_pending = 0;
    if (!api->widget_translate_coordinates(state->scrolled, state->fixed,
                                            (int)vx, (int)vy, &x, &y)) return;
    for (size_t i = state->control_count; i > 0; i--) {
        LinuxControl *control = &state->controls[i - 1];
        if (control->hidden || x < control->x || y < control->y ||
            x >= control->x + control->width || y >= control->y + control->height) continue;
        if (!zsharp_window_draggable(&state->program->window, control->element)) return;
        void *sequence = api->gesture_single_get_current_sequence(gesture);
        void *event = api->gesture_get_last_event(gesture, sequence);
        double root_x, root_y;
        if (!event || !api->event_get_root_coords(event, &root_x, &root_y)) return;
        api->gesture_set_state(gesture, 1 /* GTK_EVENT_SEQUENCE_CLAIMED */);
        if (count == 2) {
            int ignored;
            linux_command_ui(state, "toggleMaximize", &ignored);
        } else {
            state->root_x = (int)root_x;
            state->root_y = (int)root_y;
            state->drag_time = api->event_get_time(event);
            state->drag_pending = 1;
        }
        return;
    }
}

static void linux_frame_drag(void *gesture, double dx, double dy, void *data) {
    LinuxWindowState *state = data;
    (void)gesture;
    /* A click must not transfer the pointer grab to the WM until the
     * system drag threshold is reached. This keeps double clicks intact. */
    if (!state->drag_pending ||
        !state->api.drag_check_threshold(state->fixed, 0, 0, (int)dx, (int)dy)) return;
    state->drag_pending = 0;
    state->api.window_begin_move_drag(state->window, 1, state->root_x,
                                      state->root_y, state->drag_time);
}

static void button_clicked(GtkWidget *widget, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    ZSharpUIProperty *role = property(control->element, "windowControl");
    ZSharpUIProperty *left = property(control->element, "left");
    (void)widget;
    if (role && role->text_value && (!left || !left->text_value || !*left->text_value)) {
        int ignored;
        linux_command_ui(control->state, !strcmp(role->text_value, "maximize")
            ? "toggleMaximize" : role->text_value, &ignored);
        return;
    }
    run_target(control->state, control, "left");
}

static void dropdown_changed(GtkWidget *widget, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    LinuxWindowState *state = control->state;
    ZSharpUIProperty *selected = property(control->element, "selected");
    char *value = state->api.combo_box_text_get_active_text(widget);
    if (control->filtering_input) {
        if (value != NULL) state->api.g_free(value);
        return;
    }
    if (selected != NULL && value != NULL) {
        char *copy = zsharp_copy_text(value, strlen(value));
        if (copy != NULL) {
            free(selected->text_value);
            selected->text_value = copy;
            run_target(state, control, "change");
        }
    }
    if (value != NULL) state->api.g_free(value);
}

static LinuxWindowState *control_state(LinuxControl *control) {
    return control->state;
}

static int button_pressed(GtkWidget *widget, GdkEventButton *event,
                          void *data) {
    LinuxControl *control = (LinuxControl *)data;
    (void)widget;
    if (event != NULL && event->button == 3u) {
        run_target(control_state(control), control, "right");
        return 1;
    }
    return 0;
}

static int image_pressed(GtkWidget *widget, GdkEventButton *event,
                         void *data) {
    LinuxControl *control = (LinuxControl *)data;
    (void)widget;
    if (event == NULL) return 0;
    if (event->button == 1u) {
        run_target(control_state(control), control, "left");
        return 1;
    }
    if (event->button == 3u) {
        run_target(control_state(control), control, "right");
        return 1;
    }
    return 0;
}

static size_t linux_input_utf8_bytes(const char *text) {
    unsigned char first = (unsigned char)text[0];
    if (first < 0x80u) return first == 0 ? 0u : 1u;
    if ((first & 0xe0u) == 0xc0u) return 2u;
    if ((first & 0xf0u) == 0xe0u) return 3u;
    if ((first & 0xf8u) == 0xf0u) return 4u;
    return 1u;
}

static int linux_input_allowed(const ZSharpUIProperty *allowed,
                               const char *character, size_t bytes) {
    size_t index;
    if (allowed == NULL) return 1;
    for (index = 0; index < allowed->item_count; index++) {
        const char *item = allowed->items[index];
        if (strlen(item) != bytes) continue;
        if (bytes == 1 && isalpha((unsigned char)item[0]) &&
            isalpha((unsigned char)character[0])) {
            if (tolower((unsigned char)item[0]) ==
                tolower((unsigned char)character[0])) return 1;
        } else if (memcmp(item, character, bytes) == 0) return 1;
    }
    return 0;
}

static char *filter_linux_input(LinuxControl *control, const char *source,
                                int *changed) {
    ZSharpUIProperty *allowed = property(control->element,
                                          "allowedCharacters");
    ZSharpUIProperty *transform = property(control->element, "textTransform");
    ZSharpUIProperty *maximum = property(control->element, "maxLength");
    size_t limit = maximum == NULL ? (size_t)-1
        : (size_t)strtoul(maximum->text_value, NULL, 10);
    size_t length = strlen(source), input = 0, output = 0, characters = 0;
    char *filtered = (char *)malloc(length + 1);
    if (filtered == NULL) return NULL;
    *changed = 0;
    while (input < length) {
        size_t bytes = linux_input_utf8_bytes(source + input), index;
        if (input + bytes > length) bytes = 1;
        if (characters >= limit ||
            !linux_input_allowed(allowed, source + input, bytes)) {
            *changed = 1;
            input += bytes;
            continue;
        }
        for (index = 0; index < bytes; index++)
            filtered[output + index] = source[input + index];
        if (bytes == 1 && transform != NULL) {
            unsigned char value = (unsigned char)filtered[output];
            if (strcmp(transform->text_value, "uppercase") == 0)
                filtered[output] = (char)toupper(value);
            else if (strcmp(transform->text_value, "lowercase") == 0)
                filtered[output] = (char)tolower(value);
            if (filtered[output] != source[input]) *changed = 1;
        }
        output += bytes;
        input += bytes;
        characters++;
    }
    filtered[output] = '\0';
    return filtered;
}

static void entry_changed(GtkWidget *widget, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    LinuxWindowState *state = control_state(control);
    const char *text = state->api.entry_get_text(widget);
    int changed = 0;
    char *filtered;
    if (control->filtering_input) return;
    filtered = filter_linux_input(control, text, &changed);
    if (filtered == NULL) return;
    if (changed) {
        control->filtering_input = 1;
        state->api.entry_set_text(widget, filtered);
        control->filtering_input = 0;
    }
    update_contents(state, control, filtered);
    free(filtered);
}

static char *text_buffer_text(LinuxWindowState *state,
                              LinuxControl *control) {
    GtkTextIterStorage start;
    GtkTextIterStorage end;
    if (control->text_buffer == NULL) return NULL;
    memset(&start, 0, sizeof(start));
    memset(&end, 0, sizeof(end));
    state->api.text_buffer_get_start_iter(control->text_buffer, &start);
    state->api.text_buffer_get_end_iter(control->text_buffer, &end);
    return state->api.text_buffer_get_text(control->text_buffer, &start, &end,
                                           1);
}

static void text_buffer_changed(void *buffer, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    LinuxWindowState *state = control_state(control);
    char *text;
    (void)buffer;
    if (control->filtering_input) return;
    if (control->placeholder_active) {
        update_contents(state, control, "");
        return;
    }
    text = text_buffer_text(state, control);
    if (text != NULL) {
        int changed = 0;
        char *filtered = filter_linux_input(control, text, &changed);
        if (filtered != NULL) {
            if (changed) {
                control->filtering_input = 1;
                state->api.text_buffer_set_text(control->text_buffer,
                                                filtered, -1);
                control->filtering_input = 0;
            }
            update_contents(state, control, filtered);
            free(filtered);
        }
        state->api.g_free(text);
    }
}

static int multiline_focus_in(GtkWidget *widget, void *event, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    (void)widget;
    (void)event;
    if (control->placeholder_active) {
        control->placeholder_active = 0;
        control->state->api.text_buffer_set_text(control->text_buffer, "", -1);
    }
    return 0;
}

static int multiline_focus_out(GtkWidget *widget, void *event, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    LinuxWindowState *state = control_state(control);
    ZSharpUIProperty *display = property(control->element, "display");
    char *text = text_buffer_text(state, control);
    (void)widget;
    (void)event;
    if (text != NULL && text[0] == '\0' && display != NULL &&
        display->text_value != NULL && display->text_value[0] != '\0') {
        control->placeholder_active = 1;
        state->api.text_buffer_set_text(control->text_buffer,
                                        display->text_value, -1);
        update_contents(state, control, "");
    }
    if (text != NULL) state->api.g_free(text);
    return 0;
}

static void file_selected(GtkWidget *widget, void *data) {
    LinuxControl *control = (LinuxControl *)data;
    LinuxWindowState *state = control_state(control);
    char *filename = state->api.file_chooser_get_filename(widget);
    if (filename != NULL) {
        update_contents(state, control, filename);
        state->api.g_free(filename);
    }
}

static void set_control_image(LinuxWindowState *state, LinuxControl *control,
                              GdkPixbuf *image) {
    state->api.image_set_from_pixbuf(
        control->input_widget != NULL ? control->input_widget : control->widget,
        image);
}

static GdkPixbuf *read_control_image(LinuxWindowState *state, const char *file,
                                    int width, int height) {
    char *path = file == NULL ? NULL : path_join(state->project_root, file);
    GdkPixbuf *image = path == NULL || state->api.pixbuf_new_from_file_at_scale == NULL
        ? NULL : state->api.pixbuf_new_from_file_at_scale(path, width, height, 1, NULL);
    free(path);
    return image;
}

static void layout_controls(LinuxWindowState *state, int width, int height) {
    size_t index;
    ZSharpWindow *window = &state->program->window;
    ZSharpLayoutRect *rects = (ZSharpLayoutRect *)calloc(window->element_count, sizeof(*rects));
    int content_bottom = 0;
    double responsive_scale = state->layout_width > 0
        ? (double)width / (double)state->layout_width : 1.0;
    int origin_x;
    int origin_y;
    if (rects == NULL) return;
    if (state->layout_height > 0) {
        double height_scale = (double)height / (double)state->layout_height;
        if (height_scale < responsive_scale) responsive_scale = height_scale;
    }
    if (responsive_scale < 0.05) responsive_scale = 0.05;
    origin_x = (int)((width - state->layout_width * responsive_scale) /
                     2.0 + 0.5);
    origin_y = (int)((height - state->layout_height * responsive_scale) /
                     2.0 + 0.5);
    for (index = 0; index < state->control_count; index++) {
        LinuxControl *control = &state->controls[index];
        ZSharpUIElement *element = control->element;
        int fallback_width, fallback_height, w, h, x, y;
        int offset_x, offset_y;
        ZSharpUIProperty *anchor_x = property(element, "anchorX");
        ZSharpUIProperty *anchor_y = property(element, "anchorY");
        default_size(element, &fallback_width, &fallback_height);
        w = (int)((double)pixels(property(element, "width"), state->scale,
                                fallback_width) * responsive_scale + 0.5);
        h = (int)((double)pixels(property(element, "height"), state->scale,
                                fallback_height) * responsive_scale + 0.5);
        if (element->type != ZUI_TEXT) {
            if (w < 32) w = 32;
            if (h < 16) h = 16;
        } else if (w < 24) {
            w = 24;
        }
        x = origin_x + (int)(((double)state->layout_width / 2.0 +
            (double)pixels(property(element, "locationX"), state->scale, 0) -
            (double)pixels(property(element, "width"), state->scale,
                           fallback_width) / 2.0) * responsive_scale + 0.5);
        y = origin_y + (int)(((double)state->layout_height / 2.0 -
            (double)pixels(property(element, "locationY"), state->scale, 0) -
            (double)pixels(property(element, "height"), state->scale,
                           fallback_height) / 2.0) * responsive_scale + 0.5);
        offset_x = (int)((double)pixels(property(element, "locationX"),
                                        state->scale, 0) * responsive_scale + 0.5);
        offset_y = (int)((double)pixels(property(element, "locationY"),
                                        state->scale, 0) * responsive_scale + 0.5);
        if (anchor_x != NULL && strcmp(anchor_x->text_value, "left") == 0)
            x = offset_x;
        else if (anchor_x != NULL &&
                 strcmp(anchor_x->text_value, "right") == 0)
            x = width - w - offset_x;
        if (anchor_y != NULL && strcmp(anchor_y->text_value, "top") == 0)
            y = offset_y;
        else if (anchor_y != NULL &&
                 strcmp(anchor_y->text_value, "bottom") == 0)
            y = height - h - offset_y;
        rects[element - window->elements].x = x;
        rects[element - window->elements].y = y;
        rects[element - window->elements].width = w;
        rects[element - window->elements].height = h;
    }
    zsharp_window_layout(window, width, height, state->scale, rects);
    for (index = 0; index < state->control_count; index++) {
        LinuxControl *control = &state->controls[index];
        ZSharpUIElement *element = control->element;
        ZSharpLayoutRect *r = &rects[element - window->elements];
        int w = (int)r->width, h = (int)r->height, x = (int)r->x, y = (int)r->y;
        if (!control->laid_out || control->width != w || control->height != h)
            state->api.widget_set_size_request(
                control->widget, w,
                element->type == ZUI_TEXT && property(element, "height") == NULL
                    ? -1 : h);
        if (!control->laid_out || control->x != x || control->y != y)
            state->api.fixed_move(state->fixed, control->widget, x, y);
        if (element->type == ZUI_IMAGE && r->hidden) {
            if (control->image_width != 0) {
                set_control_image(state, control, NULL);
                control->image_width = 0;
                control->image_height = 0;
            }
        } else if (element->type == ZUI_IMAGE &&
                   (control->image_width != w || control->image_height != h)) {
            ZSharpUIProperty *file = property(element, "file");
            GdkPixbuf *pixbuf = read_control_image(
                state, file == NULL ? NULL : file->text_value, w, h);
            if (pixbuf != NULL) {
                set_control_image(state, control, pixbuf);
                if (state->api.object_unref != NULL)
                    state->api.object_unref(pixbuf);
                control->image_width = w;
                control->image_height = h;
            }
        }
        if (!control->laid_out || control->hidden != r->hidden)
            state->api.widget_set_visible(control->widget, !r->hidden);
        control->laid_out = 1;
        control->hidden = r->hidden;
        control->x = x;
        control->y = y;
        control->width = w;
        control->height = h;
        if (element->type == ZUI_TEXT && property(element, "height") == NULL) {
            int allocated = state->api.widget_get_allocated_height(
                control->widget);
            if (allocated > h) h = allocated;
        }
        if (!r->hidden && y + h > content_bottom) content_bottom = y + h;
    }
    free(rects);
    content_bottom = content_bottom > height ? content_bottom + 16 : height;
    state->api.widget_set_size_request(state->fixed, width, content_bottom);
}

static int label_justification(const ZSharpUIElement *element) {
    ZSharpUIProperty *alignment = property((ZSharpUIElement *)element,
                                            "textAlign");
    if (alignment != NULL && alignment->text_value != NULL) {
        if (strcmp(alignment->text_value, "right") == 0) return 1;
        if (strcmp(alignment->text_value, "center") == 0) return 2;
    }
    return 0;
}

static int update_layout(void *data) {
    LinuxWindowState *state = data;
    state->layout_id = 0;
    layout_controls(state, state->client_width, state->client_height);
    return 0;
}

static void window_allocated(GtkWidget *widget, GtkAllocation *allocation,
                             void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    (void)widget;
    if (!allocation || (state->client_width == allocation->width &&
                        state->client_height == allocation->height)) return;
    /* GTK ignores new resize requests made from size-allocate, leaving
     * controls one resize behind their hit rectangles after a restore. */
    state->client_width = allocation->width;
    state->client_height = allocation->height;
    if (!state->layout_id) state->layout_id = state->api.idle_add(update_layout, state);
}

static int autoclose_window(void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    state->autoclose_id = 0;
    state->api.widget_destroy(state->window);
    return 0;
}

static char *markup_escape(const char *text) {
    size_t length = 1;
    const char *cursor;
    char *result;
    char *out;
    for (cursor = text; *cursor != '\0'; cursor++) {
        if (*cursor == '&') length += 5;
        else if (*cursor == '<' || *cursor == '>') length += 4;
        else if (*cursor == '\"' || *cursor == '\'') length += 6;
        else length++;
    }
    result = (char *)malloc(length);
    if (result == NULL) return NULL;
    out = result;
    for (cursor = text; *cursor != '\0'; cursor++) {
        const char *replacement = NULL;
        if (*cursor == '&') replacement = "&amp;";
        else if (*cursor == '<') replacement = "&lt;";
        else if (*cursor == '>') replacement = "&gt;";
        else if (*cursor == '\"') replacement = "&quot;";
        else if (*cursor == '\'') replacement = "&apos;";
        if (replacement != NULL) {
            size_t count = strlen(replacement);
            memcpy(out, replacement, count);
            out += count;
        } else *out++ = *cursor;
    }
    *out = '\0';
    return result;
}

static GtkWidget *make_label(LinuxWindowState *state,
                             ZSharpUIElement *element) {
    ZSharpUIProperty *content = property(element, "content");
    ZSharpUIProperty *color = property(element, "color");
    const char *size = "medium";
    const char *weight = "normal";
    char *escaped;
    char *markup;
    GtkWidget *widget;
    if (element->variant != NULL) {
        if (strcmp(element->variant, "title") == 0) {
            size = "xx-large"; weight = "bold";
        } else if (strcmp(element->variant, "subtitle") == 0) size = "x-large";
        else if (strcmp(element->variant, "header") == 0) {
            size = "large"; weight = "bold";
        } else if (strcmp(element->variant, "subheader") == 0) size = "large";
    }
    escaped = markup_escape(content == NULL ? "" : content->text_value);
    if (escaped == NULL) return NULL;
    markup = (char *)malloc(strlen(escaped) + strlen(size) + strlen(weight) +
                            (color == NULL ? 7 : strlen(color->text_value)) + 64);
    if (markup == NULL) { free(escaped); return NULL; }
    sprintf(markup, "<span foreground=\"%s\" size=\"%s\" weight=\"%s\">%s</span>",
            color == NULL ? "#000000" : color->text_value, size, weight, escaped);
    widget = state->api.label_new(NULL);
    if (widget != NULL) {
        state->api.label_set_markup(widget, markup);
        state->api.label_set_line_wrap(widget, 1);
        state->api.label_set_justify(widget, label_justification(element));
    }
    free(markup);
    free(escaped);
    return widget;
}

static LinuxControl *control_for_element(LinuxWindowState *state,
                                         ZSharpUIElement *element) {
    size_t index;
    for (index = 0; index < state->control_count; index++)
        if (state->controls[index].element == element)
            return &state->controls[index];
    return NULL;
}

static int update_label(LinuxWindowState *state, LinuxControl *control,
                        char *error, size_t error_size) {
    ZSharpUIElement *element = control->element;
    ZSharpUIProperty *content = property(element, "content");
    ZSharpUIProperty *color = property(element, "color");
    const char *size = "medium";
    const char *weight = "normal";
    char *escaped;
    char *markup;
    if (element->variant != NULL) {
        if (strcmp(element->variant, "title") == 0) {
            size = "xx-large";
            weight = "bold";
        } else if (strcmp(element->variant, "subtitle") == 0) {
            size = "x-large";
        } else if (strcmp(element->variant, "header") == 0) {
            size = "large";
            weight = "bold";
        } else if (strcmp(element->variant, "subheader") == 0) {
            size = "large";
        }
    }
    escaped = markup_escape(content == NULL ? "" : content->text_value);
    if (escaped == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    markup = (char *)malloc(strlen(escaped) + strlen(size) + strlen(weight) +
        (color == NULL ? 7 : strlen(color->text_value)) + 64);
    if (markup == NULL) {
        free(escaped);
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    sprintf(markup,
            "<span foreground=\"%s\" size=\"%s\" weight=\"%s\">%s</span>",
            color == NULL ? "#000000" : color->text_value,
            size, weight, escaped);
    state->api.label_set_markup(control->widget, markup);
    free(markup);
    free(escaped);
    state->api.label_set_justify(control->widget,
                                 label_justification(element));
    layout_controls(state,
        state->api.widget_get_allocated_width(state->scrolled),
        state->api.widget_get_allocated_height(state->scrolled));
    return 1;
}

static GtkAllocation linux_design_rect(LinuxWindowState *state, int use_allocation) {
    ZSharpUIElement *design = design_element(&state->program->window);
    LinuxMonitor monitor = linux_monitor(state, 0);
    GtkAllocation bounds = monitor.bounds;
    GtkAllocation rect;
    int horizontal = state->edge == EDGE_TOP || state->edge == EDGE_BOTTOM;
    int vertical = state->edge == EDGE_LEFT || state->edge == EDGE_RIGHT;
    rect.width = pixels(property(design, "width"), state->scale,
                        horizontal ? bounds.width : bounds.width / 4);
    rect.height = pixels(property(design, "height"), state->scale,
                         vertical ? bounds.height : bounds.height / 4);
    if (use_allocation) {
        GtkAllocation frame;
        state->api.window_get_frame_extents(state->api.widget_get_window(state->window), &frame);
        rect.width = frame.width;
        rect.height = frame.height;
    }
    int dx = bounds.width - rect.width, dy = bounds.height - rect.height;
    rect.x = bounds.x + (state->edge == EDGE_LEFT ? 0 : state->edge == EDGE_RIGHT ? dx : dx / 2);
    rect.y = bounds.y + (state->edge == EDGE_TOP ? 0 : state->edge == EDGE_BOTTOM ? dy : dy / 2);
    rect.x += pixels(property(design, "locationX"), state->scale, 0);
    rect.y -= pixels(property(design, "locationY"), state->scale, 0);
    return rect;
}

static void position_window_from_design(LinuxWindowState *state) {
    GtkAllocation rect = linux_design_rect(state, 0);
    state->api.window_move(state->window, rect.x, rect.y);
}

static int linux_reflow_panel(void *data) {
    LinuxWindowState *state = data;
    state->reflow_id = 0;
    void *surface = state->api.widget_get_window(state->window);
    if (!surface || !state->api.widget_get_visible(state->window)) return 0;
    unsigned int flags = state->api.gdk_window_get_state(surface);
    if (flags & (2 | 4 | 16)) { /* iconified, maximized or fullscreen */
        linux_update_strut(state, 0);
        return 0;
    }
    GtkAllocation rect = linux_design_rect(state, 1), current;
    state->api.window_get_frame_extents(surface, &current);
    if (rect.x != current.x || rect.y != current.y) {
        state->api.window_move(state->window, rect.x, rect.y);
        return 0;
    }
    linux_update_strut(state, 1);
    return 0;
}

static int linux_panel_configured(GtkWidget *widget, void *event, void *data) {
    LinuxWindowState *state = data;
    (void)widget;
    (void)event;
    if (!state->reflow_id)
        state->reflow_id = state->api.idle_add(linux_reflow_panel, state);
    return 0;
}

static void linux_panel_unmapped(GtkWidget *widget, void *data) {
    (void)widget;
    linux_update_strut(data, 0);
}

static void linux_monitors_changed(void *screen, void *data) {
    LinuxWindowState *state = data;
    (void)screen;
    state->scale = linux_monitor(state, 0).scale;
    GtkAllocation rect = linux_design_rect(state, 0);
    if (state->edge != EDGE_NONE) {
        state->api.window_resize(state->window, rect.width, rect.height);
        linux_panel_configured(NULL, NULL, state);
    }
    state->api.window_move(state->window, rect.x, rect.y);
}

static int set_window_property_ui(void *data, const char *path,
                                  ZSharpWindowValueType value_type,
                                  const char *text_value, ZSharpUIUnit unit,
                                  char *error, size_t error_size) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    ZSharpUIElement *element = NULL;
    ZSharpUIProperty *changed = NULL;
    LinuxControl *control;
    if (!zsharp_window_model_set(state->program, path, value_type, text_value,
                                 unit, &element, &changed,
                                 error, error_size)) return 0;
    if (element->type == ZUI_DESIGN) {
        if (strcmp(changed->name, "title") == 0) {
            state->api.window_set_title(state->window, changed->text_value);
        } else if (strcmp(changed->name, "background") == 0) {
            if (!apply_css(state, state->fixed, &state->background_css,
                           "#zsharp-window-background", changed->text_value,
                           error, error_size)) return 0;
        } else if (strcmp(changed->name, "scalable") == 0) {
            state->api.window_set_resizable(state->window,
                                             changed->status_value);
        } else if (strcmp(changed->name, "width") == 0 ||
                   strcmp(changed->name, "height") == 0) {
            GtkAllocation rect = linux_design_rect(state, 0);
            state->api.window_resize(state->window, rect.width, rect.height);
            position_window_from_design(state);
        } else if (strcmp(changed->name, "locationX") == 0 ||
                   strcmp(changed->name, "locationY") == 0) {
            position_window_from_design(state);
        } else if (strcmp(changed->name, "icon") == 0 &&
                   state->api.window_set_icon_from_file != NULL) {
            char *icon = path_join(state->project_root, changed->text_value);
            int loaded = icon != NULL && state->api.window_set_icon_from_file(
                state->window, icon, NULL);
            if (!loaded) {
                free(icon);
                snprintf(error, error_size, "could not load window icon '%s'",
                         changed->text_value);
                return 0;
            }
            free(state->icon_path);
            state->icon_path = icon;
            linux_tray_update_icon(state);
        }
    } else {
        control = control_for_element(state, element);
        if (control == NULL) {
            snprintf(error, error_size, "UI element '%s' is not active",
                     element->name);
            return 0;
        }
        if (element->type == ZUI_TEXT &&
            (strcmp(changed->name, "content") == 0 ||
             strcmp(changed->name, "color") == 0 ||
             strcmp(changed->name, "textAlign") == 0)) {
            if (!update_label(state, control, error, error_size)) return 0;
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "text") == 0) {
            state->api.button_set_label(control->widget, changed->text_value);
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "buttonColor") == 0) {
            if (!apply_css(state, control->widget, &control->css_provider,
                           "button", changed->text_value,
                           error, error_size)) return 0;
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "textColor") == 0) {
            GdkRGBA color;
            if (state->api.widget_override_color != NULL &&
                parse_rgba(changed->text_value, &color))
                state->api.widget_override_color(control->widget, 0, &color);
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "display") == 0 &&
                   !control->is_image_input) {
            if (control->is_multiline) {
                if (control->placeholder_active)
                    state->api.text_buffer_set_text(control->text_buffer,
                                                    changed->text_value, -1);
            } else {
                state->api.entry_set_placeholder_text(control->widget,
                                                       changed->text_value);
            }
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "contents") == 0) {
            control->placeholder_active = 0;
            if (!control->is_image_input) {
                /* GTK emits changed during deletion, before inserting the new
                 * text. Keep the model's string alive until the insert ends. */
                control->filtering_input = 1;
                if (control->is_multiline)
                    state->api.text_buffer_set_text(control->text_buffer,
                                                    changed->text_value, -1);
                else
                    state->api.entry_set_text(control->widget,
                                              changed->text_value);
                control->filtering_input = 0;
                if (control->is_multiline)
                    text_buffer_changed(control->text_buffer, control);
                else
                    entry_changed(control->widget, control);
            }
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "focus") == 0) {
            state->api.widget_grab_focus(changed->status_value
                ? (control->input_widget != NULL
                    ? control->input_widget : control->widget)
                : state->fixed);
        } else if (element->type == ZUI_DROPDOWN &&
                   strcmp(changed->name, "selected") == 0) {
            ZSharpUIProperty *options = property(element, "options");
            size_t option_index;
            for (option_index = 0; options != NULL &&
                 option_index < options->item_count; option_index++)
                if (strcmp(options->items[option_index],
                           changed->text_value) == 0) {
                    control->filtering_input = 1;
                    state->api.combo_box_set_active(
                        control->widget, (int)option_index);
                    control->filtering_input = 0;
                    break;
                }
        } else if (element->type == ZUI_DROPDOWN &&
                   (strcmp(changed->name, "dropdownColor") == 0 ||
                    strcmp(changed->name, "textColor") == 0)) {
            GdkRGBA color;
            if (parse_rgba(changed->text_value, &color)) {
                if (strcmp(changed->name, "dropdownColor") == 0 &&
                    state->api.widget_override_background_color != NULL)
                    state->api.widget_override_background_color(
                        control->widget, 0, &color);
                else if (state->api.widget_override_color != NULL)
                    state->api.widget_override_color(
                        control->widget, 0, &color);
            }
        } else if (element->type == ZUI_IMAGE &&
                   strcmp(changed->name, "file") == 0) {
            int width = control->width;
            int height = control->height;
            GdkPixbuf *pixbuf = read_control_image(state, changed->text_value,
                                                   width, height);
            if (pixbuf == NULL) {
                snprintf(error, error_size, "could not load image '%s'",
                         changed->text_value);
                return 0;
            }
            if (!control->hidden) {
                set_control_image(state, control, pixbuf);
                control->image_width = width;
                control->image_height = height;
            }
            if (state->api.object_unref != NULL)
                state->api.object_unref(pixbuf);
        }
        if (changed->type == ZUI_PROPERTY_MEASUREMENT ||
            strcmp(changed->name, "anchorX") == 0 ||
            strcmp(changed->name, "anchorY") == 0 ||
            (element->type == ZUI_TEXT &&
             strcmp(changed->name, "content") == 0))
            layout_controls(state,
                state->api.widget_get_allocated_width(state->scrolled),
                state->api.widget_get_allocated_height(state->scrolled));
    }
    return 1;
}

static int linux_window_cancelled(void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    return __atomic_load_n(&state->closing, __ATOMIC_ACQUIRE) != 0;
}

/* Application.Quit ends the group. Window.close destroys just its target.
 * Keep all runtimes allocated until the VM has joined every callback. */
static int linux_quit_group(void *data) {
    LinuxWindowState *state = data;
    LinuxWindowGroup *group = state->group;
    for (size_t i = 0; i < group->count; ++i)
        __atomic_store_n(&group->windows[i].closing, 1, __ATOMIC_RELEASE);
    if (group->running) state->api.main_quit();
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static void linux_window_request_close(void *data) {
    LinuxWindowState *state = data;
    if (!state) return;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    if (linux_window_cancelled(state) || !state->api.idle_add(linux_quit_group, state))
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
}

static int linux_reap_tasks(void *data) {
    LinuxWindowState *state = data;
    if (!linux_window_cancelled(state) &&
        !state->callback(state->callback_data, ZSHARP_WINDOW_TASKS_REAP,
                         &state->runtime, state->callback_error,
                         sizeof(state->callback_error)))
        show_callback_error(state, state->callback_error);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static void linux_task_finished(void *data) {
    LinuxWindowState *state = data;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    if (linux_window_cancelled(state) || state->api.idle_add(linux_reap_tasks, state) == 0)
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
}

static void linux_tray_dispose(LinuxWindowState *state) {
    void *icon = state->tray_icon;
    GtkWidget *menu = state->tray_menu;
    /* Clear before GObject notifications can reenter the tray callbacks. */
    state->tray_icon = NULL;
    state->tray_menu = NULL;
    state->in_tray = 0;
    if (state->group->tray_owner == state) state->group->tray_owner = NULL;
    if (icon != NULL) {
        state->api.status_icon_set_visible(icon, 0);
        state->api.object_unref(icon);
    }
    if (menu != NULL) {
        state->api.widget_destroy(menu);
        state->api.object_unref(menu);
    }
}

static void linux_tray_show(void *icon, void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    (void)icon;
    if (!state->in_tray) return;
    state->in_tray = 0;
    for (size_t i = 0; i < state->group->count; ++i) {
        LinuxWindowState *peer = &state->group->windows[i];
        if (peer->restore_from_tray && !linux_window_cancelled(peer))
            state->api.widget_set_visible(peer->window, 1);
        peer->restore_from_tray = 0;
    }
    if (!linux_window_cancelled(state) && !state->no_activate &&
        state->api.widget_get_visible(state->window) && state->api.window_present)
        state->api.window_present(state->window);
}

static void linux_tray_exit(void *item, void *data) {
    (void)item;
    linux_window_request_close(data);
}

static void linux_tray_popup(void *icon, unsigned int button,
                              unsigned int time, void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    if (linux_window_cancelled(state) || state->tray_menu == NULL) return;
    state->api.menu_popup(state->tray_menu, NULL, NULL,
                          state->api.status_icon_position_menu, icon,
                          button, time);
}

static void linux_tray_embedded_changed(void *icon, void *parameter,
                                         void *data) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    (void)parameter;
    /* Losing the panel/tray must never strand an otherwise running app. */
    if (state->tray_icon == icon && state->in_tray &&
        !linux_window_cancelled(state) &&
        !state->api.status_icon_is_embedded(icon)) linux_tray_show(icon, state);
}

static int linux_tray_create(LinuxWindowState *state, char *error,
                              size_t error_size) {
    GtkApi *api = &state->api;
    GtkWidget *show, *exit;
    ZSharpUIElement *design;
    ZSharpUIProperty *value;
    const char *title;
    if (api->status_icon_new == NULL ||
        api->status_icon_set_from_icon_name == NULL ||
        api->status_icon_set_visible == NULL ||
        api->status_icon_is_embedded == NULL ||
        api->status_icon_position_menu == NULL || api->menu_new == NULL ||
        api->menu_item_new_with_label == NULL ||
        api->menu_shell_append == NULL || api->menu_popup == NULL ||
        api->window_present == NULL || api->object_unref == NULL ||
        api->object_ref_sink == NULL) {
        snprintf(error, error_size,
                 "tray mode requires GTK 3 StatusIcon and menu support; "
                 "the application window remains open");
        return 0;
    }
    state->tray_icon = api->status_icon_new();
    state->tray_menu = api->menu_new();
    if (state->tray_menu != NULL) api->object_ref_sink(state->tray_menu);
    if (state->tray_icon == NULL || state->tray_menu == NULL) goto failed;
    show = api->menu_item_new_with_label("Show");
    if (show == NULL) goto failed;
    api->menu_shell_append(state->tray_menu, show);
    exit = api->menu_item_new_with_label("Exit");
    if (exit == NULL) goto failed;
    api->menu_shell_append(state->tray_menu, exit);
    api->signal_connect_data(show, "activate", (void *)linux_tray_show,
                              state, NULL, 0);
    api->signal_connect_data(exit, "activate", (void *)linux_tray_exit,
                              state, NULL, 0);
    api->signal_connect_data(state->tray_icon, "activate",
                              (void *)linux_tray_show, state, NULL, 0);
    api->signal_connect_data(state->tray_icon, "popup-menu",
                              (void *)linux_tray_popup, state, NULL, 0);
    api->signal_connect_data(state->tray_icon, "notify::embedded",
                              (void *)linux_tray_embedded_changed,
                              state, NULL, 0);
    design = design_element(&state->program->window);
    value = design == NULL ? NULL : property(design, "title");
    title = value == NULL ? state->program->window.name : value->text_value;
    if (api->status_icon_set_title != NULL)
        api->status_icon_set_title(state->tray_icon, title);
    if (api->status_icon_set_tooltip_text != NULL)
        api->status_icon_set_tooltip_text(state->tray_icon, title);
    api->status_icon_set_from_icon_name(state->tray_icon, "zsharp");
    linux_tray_update_icon(state);
    api->widget_show_all(state->tray_menu);
    api->status_icon_set_visible(state->tray_icon, 1);
    return 1;
failed:
    linux_tray_dispose(state);
    snprintf(error, error_size,
             "could not create the application tray icon and menu; "
             "the application window remains open");
    return 0;
}

static void linux_finish_tray_request(LinuxQuitRequest *request, int result,
                                       const char *message) {
    LinuxWindowState *state = request->state;
    request->result = result;
    if (message != NULL)
        snprintf(request->error, sizeof(request->error), "%s", message);
    if (request->owns_pending) state->tray_pending = 0;
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
}

static int linux_poll_tray_request(void *data) {
    LinuxQuitRequest *request = (LinuxQuitRequest *)data;
    LinuxWindowState *state = request->state;
    if (linux_window_cancelled(state)) {
        linux_tray_dispose(state);
        linux_finish_tray_request(request, 0, "the window is closing");
        return 0;
    }
    if (state->tray_icon != NULL &&
        state->api.status_icon_is_embedded(state->tray_icon)) {
        /* Visibility alone is not proof of a usable Linux notification area. */
        state->in_tray = 1;
        for (size_t i = 0; i < state->group->count; ++i) {
            LinuxWindowState *peer = &state->group->windows[i];
            if (linux_window_cancelled(peer)) continue;
            peer->restore_from_tray = peer->api.widget_get_visible(peer->window);
            if (peer->restore_from_tray) peer->api.widget_set_visible(peer->window, 0);
        }
        linux_finish_tray_request(request, 1, NULL);
        return 0;
    }
    if (request->attempts-- == 0) {
        linux_tray_show(NULL, state);
        linux_tray_dispose(state);
        linux_finish_tray_request(request, 0,
            "no compatible Linux system-tray host is available "
            "(GTK StatusIcon requires an X11 notification area; "
            "GNOME/Wayland may not provide one); the window remains open");
        return 0;
    }
    return 1;
}

static int linux_apply_tray_request(void *data) {
    LinuxQuitRequest *request = (LinuxQuitRequest *)data;
    LinuxWindowState *state = request->state;
    if (linux_window_cancelled(state)) {
        linux_finish_tray_request(request, 0, "the window is closing");
        return 0;
    }
    LinuxWindowState *owner = state->group->tray_owner;
    if (owner && owner->in_tray) {
        linux_finish_tray_request(request, 1, NULL);
        return 0;
    }
    if (owner && owner->tray_pending) {
        linux_finish_tray_request(request, 0,
                                   "an application tray request is already pending");
        return 0;
    }
    if (owner && owner != state) linux_tray_dispose(owner);
    state->group->tray_owner = state;
    state->tray_pending = 1;
    request->owns_pending = 1;
    request->attempts = 40;
    if (state->tray_icon == NULL &&
        !linux_tray_create(state, request->error, sizeof(request->error))) {
        linux_tray_show(NULL, state);
        linux_finish_tray_request(request, 0, NULL);
        return 0;
    }
    if (linux_poll_tray_request(request) &&
        state->api.timeout_add(25, linux_poll_tray_request, request) == 0) {
        linux_tray_show(NULL, state);
        linux_tray_dispose(state);
        linux_finish_tray_request(request, 0,
                                   "could not schedule tray-host detection; "
                                   "the application window remains open");
    }
    return 0;
}

static int linux_window_request_quit(void *data, ZSharpApplicationQuitMode mode,
                                      char *error, size_t error_size) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    LinuxQuitRequest *request;
    struct timespec pause = {0, 1000000L};
    int result;
    if (state == NULL || linux_window_cancelled(state)) {
        snprintf(error, error_size, "the application window is closing");
        return 0;
    }
    if (mode == ZAPPLICATION_QUIT_REGULAR) {
        linux_window_request_close(state);
        return 1;
    }
    if (mode != ZAPPLICATION_QUIT_TRAY) {
        snprintf(error, error_size, "unknown application quit mode");
        return 0;
    }
    request = (LinuxQuitRequest *)calloc(1, sizeof(*request));
    if (request == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    request->state = state;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    if (linux_window_cancelled(state) ||
        state->api.idle_add(linux_apply_tray_request, request) == 0) {
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        free(request);
        snprintf(error, error_size, "could not schedule an application tray request");
        return 0;
    }
    while (!__atomic_load_n(&request->done, __ATOMIC_ACQUIRE))
        nanosleep(&pause, NULL);
    result = request->result;
    if (!result) snprintf(error, error_size, "%s", request->error);
    free(request);
    return result;
}

static int apply_property_request(void *data) {
    LinuxPropertyRequest *request = (LinuxPropertyRequest *)data;
    LinuxWindowState *state = request->state;
    if (linux_window_cancelled(state)) {
        snprintf(request->error, sizeof(request->error),
                 "the window is closing");
        request->result = 0;
    } else {
        request->result = set_window_property_ui(
            state, request->path, request->value_type, request->text_value,
            request->unit, request->error, sizeof(request->error));
    }
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static int get_window_property_ui(LinuxWindowState *state, const char *path,
                                  ZSharpWindowReadType *value_type,
                                  char **text_value, char *error,
                                  size_t error_size) {
    ZSharpUIElement *element = NULL;
    ZSharpWindowInputField field;
    LinuxControl *control;
    ZSharpUIProperty *contents;
    size_t cursor_characters = 0;
    size_t cursor_bytes;
    size_t total_characters;
    size_t total_lines;
    size_t current_line;
    size_t current_column;
    if (!zsharp_window_model_resolve_input(
            state->program, path, &element, &field, error, error_size))
        return 0;
    control = control_for_element(state, element);
    if (control == NULL) {
        snprintf(error, error_size, "textInput '%s' is not active",
                 element->name);
        return 0;
    }
    if (element->type == ZUI_DROPDOWN) {
        contents = property(element, "selected");
        if (contents == NULL || contents->text_value == NULL) {
            snprintf(error, error_size, "dropdown '%s' has no selection",
                     element->name);
            return 0;
        }
        *value_type = ZWINDOW_READ_TEXT;
        *text_value = zsharp_copy_text(contents->text_value,
                                       strlen(contents->text_value));
        if (*text_value == NULL) snprintf(error, error_size, "out of memory");
        return *text_value != NULL;
    }
    if (!control->is_image_input) {
        if (control->is_multiline) {
            if (control->placeholder_active) {
                update_contents(state, control, "");
            } else {
                GtkTextIterStorage caret;
                void *mark;
                char *text = text_buffer_text(state, control);
                if (text != NULL) {
                    update_contents(state, control, text);
                    state->api.g_free(text);
                }
                memset(&caret, 0, sizeof(caret));
                mark = state->api.text_buffer_get_insert(control->text_buffer);
                if (mark != NULL) {
                    int offset;
                    state->api.text_buffer_get_iter_at_mark(
                        control->text_buffer, &caret, mark);
                    offset = state->api.text_iter_get_offset(&caret);
                    if (offset > 0) cursor_characters = (size_t)offset;
                }
            }
        } else {
            int offset;
            update_contents(state, control,
                            state->api.entry_get_text(control->widget));
            offset = state->api.editable_get_position(control->widget);
            if (offset > 0) cursor_characters = (size_t)offset;
        }
    }
    contents = property(element, "contents");
    if (contents == NULL || contents->text_value == NULL) {
        snprintf(error, error_size, "textInput '%s' has no contents",
                 element->name);
        return 0;
    }
    if (field == ZWINDOW_INPUT_CONTENTS) {
        *value_type = ZWINDOW_READ_TEXT;
        *text_value = zsharp_copy_text(contents->text_value,
                                       strlen(contents->text_value));
        if (*text_value == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        return 1;
    }
    cursor_bytes = zsharp_window_utf8_byte_offset(contents->text_value,
                                                   cursor_characters);
    zsharp_window_text_metrics(contents->text_value, cursor_bytes,
                               &total_characters, &total_lines,
                               &current_line, &current_column);
    *value_type = ZWINDOW_READ_NUMBER;
    *text_value = zsharp_window_copy_size(
        field == ZWINDOW_INPUT_TOTAL_CHARACTERS ? total_characters :
        field == ZWINDOW_INPUT_CURRENT_COLUMN ? current_column :
        field == ZWINDOW_INPUT_TOTAL_LINES ? total_lines : current_line);
    if (*text_value == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    return 1;
}

static int apply_read_request(void *data) {
    LinuxReadRequest *request = (LinuxReadRequest *)data;
    LinuxWindowState *state = request->state;
    if (linux_window_cancelled(state)) {
        snprintf(request->error, sizeof(request->error),
                 "the window is closing");
        request->result = 0;
    } else {
        request->result = get_window_property_ui(
            state, request->path, &request->value_type, &request->text_value,
            request->error, sizeof(request->error));
    }
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static int runtime_set_window_property(void *data, const char *path,
                                       ZSharpWindowValueType value_type,
                                       const char *text_value,
                                       ZSharpUIUnit unit, char *error,
                                       size_t error_size) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    LinuxPropertyRequest *request;
    struct timespec pause = {0, 1000000L};
    if (linux_window_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    request = (LinuxPropertyRequest *)calloc(1, sizeof(*request));
    if (request == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    request->state = state;
    request->path = path;
    request->value_type = value_type;
    request->text_value = text_value;
    request->unit = unit;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    if (linux_window_cancelled(state)) {
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        free(request);
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    if (state->api.idle_add(apply_property_request, request) == 0) {
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        free(request);
        snprintf(error, error_size, "could not schedule a window update");
        return 0;
    }
    while (!__atomic_load_n(&request->done, __ATOMIC_ACQUIRE))
        nanosleep(&pause, NULL);
    if (!request->result) {
        snprintf(error, error_size, "%s",
                 request->error[0] == '\0' ? "the window update failed"
                                           : request->error);
    }
    {
        int result = request->result;
        free(request);
        return result;
    }
}

static int runtime_get_window_property(void *data, const char *path,
                                       ZSharpWindowReadType *value_type,
                                       char **text_value, char *error,
                                       size_t error_size) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    LinuxReadRequest *request;
    struct timespec pause = {0, 1000000L};
    if (linux_window_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    request = (LinuxReadRequest *)calloc(1, sizeof(*request));
    if (request == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    request->state = state;
    request->path = path;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    if (linux_window_cancelled(state)) {
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        free(request);
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    if (state->api.idle_add(apply_read_request, request) == 0) {
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
        free(request);
        snprintf(error, error_size, "could not schedule a window read");
        return 0;
    }
    while (!__atomic_load_n(&request->done, __ATOMIC_ACQUIRE))
        nanosleep(&pause, NULL);
    if (!request->result) {
        snprintf(error, error_size, "%s",
                 request->error[0] == '\0' ? "the window read failed"
                                           : request->error);
    } else {
        *value_type = request->value_type;
        *text_value = request->text_value;
    }
    {
        int result = request->result;
        free(request);
        return result;
    }
}

static double monotonic_milliseconds(void) {
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (double)value.tv_sec * 1000.0 +
           (double)value.tv_nsec / 1000000.0;
}

static int wait_with_window_events(void *data, const char *milliseconds,
                                   char *error, size_t error_size) {
    LinuxWindowState *state = (LinuxWindowState *)data;
    char *end;
    double duration = strtod(milliseconds, &end);
    double deadline;
    if (end == milliseconds || *end != '\0' || !isfinite(duration) ||
        duration < 0.0 || duration > 604800000.0) {
        snprintf(error, error_size,
                 "wait/delay must be between 0ms and 604800000ms");
        return 0;
    }
    deadline = monotonic_milliseconds() + duration;
    while (monotonic_milliseconds() < deadline) {
        struct timespec pause = {0, 1000000L};
        if (linux_window_cancelled(state)) {
            snprintf(error, error_size, "the window is closing");
            return 0;
        }
        nanosleep(&pause, NULL);
    }
    return !linux_window_cancelled(state);
}

static int create_controls(LinuxWindowState *state, int width, int height,
                           char *error, size_t error_size) {
    ZSharpWindow *window = &state->program->window;
    size_t index;
    state->controls = (LinuxControl *)calloc(window->element_count,
                                             sizeof(*state->controls));
    if (state->controls == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (index = 0; index < window->element_count; index++) {
        ZSharpUIElement *element = &window->elements[index];
        LinuxControl *control;
        GtkWidget *widget = NULL;
        int fallback_width, fallback_height, w, h;
        if (element->type == ZUI_DESIGN) continue;
        control = &state->controls[state->control_count];
        control->element = element;
        control->state = state;
        default_size(element, &fallback_width, &fallback_height);
        w = pixels(property(element, "width"), state->scale, fallback_width);
        h = pixels(property(element, "height"), state->scale, fallback_height);
        if (element->type == ZUI_TEXT) {
            widget = make_label(state, element);
        } else if (element->type == ZUI_CONTAINER) {
            /* Child elements already have absolute placements in the shared
             * fixed layout. A passive layer keeps them clickable. */
            widget = state->api.fixed_new();
        } else if (element->type == ZUI_BUTTON) {
            ZSharpUIProperty *text = property(element, "text");
            GdkRGBA color;
            widget = state->api.button_new_with_label(
                text == NULL ? "" : text->text_value);
            if (widget != NULL && state->api.widget_override_background_color != NULL &&
                property(element, "buttonColor") != NULL &&
                parse_rgba(property(element, "buttonColor")->text_value, &color))
                state->api.widget_override_background_color(widget, 0, &color);
            if (widget != NULL && state->api.widget_override_color != NULL &&
                property(element, "textColor") != NULL &&
                parse_rgba(property(element, "textColor")->text_value, &color))
                state->api.widget_override_color(widget, 0, &color);
        } else if (element->type == ZUI_IMAGE) {
            control->input_widget = state->api.image_new_from_pixbuf(NULL);
            if (property(element, "left") != NULL ||
                property(element, "right") != NULL) {
                widget = state->api.event_box_new();
                if (widget != NULL && control->input_widget != NULL)
                    state->api.container_add(widget, control->input_widget);
            } else {
                widget = control->input_widget;
                control->input_widget = NULL;
            }
        } else if (element->type == ZUI_DROPDOWN) {
            ZSharpUIProperty *options = property(element, "options");
            ZSharpUIProperty *selected = property(element, "selected");
            size_t option_index;
            int selected_index = -1;
            widget = state->api.combo_box_text_new();
            for (option_index = 0; widget != NULL && options != NULL &&
                 option_index < options->item_count; option_index++) {
                state->api.combo_box_text_append_text(
                    widget, options->items[option_index]);
                if (selected != NULL && selected->text_value != NULL &&
                    strcmp(selected->text_value,
                           options->items[option_index]) == 0)
                    selected_index = (int)option_index;
            }
            if (widget != NULL)
                state->api.combo_box_set_active(widget, selected_index);
            if (widget != NULL) {
                GdkRGBA color;
                if (state->api.widget_override_background_color != NULL &&
                    property(element, "dropdownColor") != NULL &&
                    parse_rgba(property(element, "dropdownColor")->text_value,
                               &color))
                    state->api.widget_override_background_color(
                        widget, 0, &color);
                if (state->api.widget_override_color != NULL &&
                    property(element, "textColor") != NULL &&
                    parse_rgba(property(element, "textColor")->text_value,
                               &color))
                    state->api.widget_override_color(widget, 0, &color);
            }
        } else {
            ZSharpUIProperty *type = property(element, "type");
            ZSharpUIProperty *display = property(element, "display");
            control->is_image_input = type != NULL &&
                strcmp(type->text_value, "image") == 0;
            control->is_multiline = !control->is_image_input &&
                status_property(element, "multiline", 0);
            if (control->is_image_input)
                widget = state->api.file_chooser_button_new(
                    display == NULL ? "Choose an image" : display->text_value,
                    0);
            else if (control->is_multiline) {
                int wraps = status_property(element, "wrap", 1);
                control->input_widget = state->api.text_view_new();
                widget = state->api.scrolled_window_new(NULL, NULL);
                if (widget != NULL && control->input_widget != NULL) {
                    control->text_buffer = state->api.text_view_get_buffer(
                        control->input_widget);
                    state->api.text_view_set_wrap_mode(control->input_widget,
                                                       wraps ? 3 : 0);
                    state->api.scrolled_window_set_policy(widget,
                                                          wraps ? 2 : 1, 1);
                    state->api.container_add(widget, control->input_widget);
                    if (display != NULL && display->text_value != NULL &&
                        display->text_value[0] != '\0') {
                        control->placeholder_active = 1;
                        state->api.text_buffer_set_text(control->text_buffer,
                                                        display->text_value,
                                                        -1);
                    }
                }
            }
            else {
                widget = state->api.entry_new();
                if (widget != NULL && display != NULL)
                    state->api.entry_set_placeholder_text(widget,
                                                          display->text_value);
                if (widget != NULL) {
                    ZSharpUIProperty *maximum = property(element, "maxLength");
                    ZSharpUIProperty *alignment = property(element, "textAlign");
                    if (maximum != NULL)
                        state->api.entry_set_max_length(
                            widget, (int)strtol(maximum->text_value, NULL, 10));
                    if (alignment != NULL)
                        state->api.entry_set_alignment(
                            widget,
                            strcmp(alignment->text_value, "center") == 0
                                ? 0.5f
                                : strcmp(alignment->text_value, "right") == 0
                                    ? 1.0f : 0.0f);
                }
            }
        }
        if (widget == NULL) {
            snprintf(error, error_size, "could not create UI element '%s'",
                     element->name);
            return 0;
        }
        control->widget = widget;
        state->api.widget_show_all(widget);
        state->api.widget_set_no_show_all(widget, 1);
        state->api.widget_set_size_request(widget, w, h);
        state->api.fixed_put(state->fixed, widget, 0, 0);
        if (!apply_element_zss(state, control, error, error_size)) return 0;
        if (element->type == ZUI_CONTAINER) {
            ZSharpUIProperty *fill = property(element, "background");
            state->api.signal_connect_data(widget, "draw",
                (void *)draw_fixed_background, &state->api, NULL, 0);
            if (fill && !apply_css(state, widget, &control->css_provider, "*",
                                   fill->text_value, error, error_size)) return 0;
        }
        if (element->type == ZUI_BUTTON) {
            state->api.signal_connect_data(widget, "clicked",
                (void *)button_clicked, control, NULL, 0);
            state->api.signal_connect_data(widget, "button-press-event",
                (void *)button_pressed, control, NULL, 0);
        } else if (element->type == ZUI_DROPDOWN) {
            state->api.signal_connect_data(widget, "changed",
                (void *)dropdown_changed, control, NULL, 0);
        } else if (element->type == ZUI_IMAGE &&
                   (property(element, "left") != NULL ||
                    property(element, "right") != NULL)) {
            state->api.signal_connect_data(widget, "button-press-event",
                (void *)image_pressed, control, NULL, 0);
        } else if (element->type == ZUI_TEXT_INPUT) {
            if (control->is_image_input) {
                state->api.signal_connect_data(widget, "file-set",
                    (void *)file_selected, control, NULL, 0);
            } else if (control->is_multiline) {
                state->api.signal_connect_data(control->text_buffer, "changed",
                    (void *)text_buffer_changed, control, NULL, 0);
                state->api.signal_connect_data(control->input_widget,
                    "focus-in-event", (void *)multiline_focus_in,
                    control, NULL, 0);
                state->api.signal_connect_data(control->input_widget,
                    "focus-out-event", (void *)multiline_focus_out,
                    control, NULL, 0);
            } else {
                state->api.signal_connect_data(widget, "changed",
                    (void *)entry_changed, control, NULL, 0);
            }
        }
        state->control_count++;
        if (element->type == ZUI_BUTTON &&
            property(element, "buttonColor") != NULL &&
            zsharp_paint_is_gradient_text(
                property(element, "buttonColor")->text_value)) {
            if (!apply_css(state, widget, &control->css_provider, "button",
                           property(element, "buttonColor")->text_value,
                           error, error_size)) return 0;
        }
    }
    layout_controls(state, width, height);
    return 1;
}

static int linux_create_window(LinuxWindowState *state, ZSharpProgram *program,
                               const char *project_root, ZSharpWindowCallback callback,
                               void *user_data, char *error, size_t error_size) {
    ZSharpUIElement *design = design_element(&program->window);
    ZSharpUIProperty *value;
    if (!design) {
        snprintf(error, error_size, "window bytecode has no design");
        return 0;
    }
    state->program = program;
    state->project_root = project_root;
    state->callback = callback;
    state->callback_data = user_data;
    state->ui_thread = pthread_self();
    state->runtime.state = state;
    state->runtime.set_property = runtime_set_window_property;
    state->runtime.get_property = runtime_get_window_property;
    state->runtime.wait = wait_with_window_events;
    state->runtime.is_cancelled = linux_window_cancelled;
    state->runtime.task_finished = linux_task_finished;
    state->runtime.request_close = linux_window_request_close;
    state->runtime.request_quit = linux_window_request_quit;
    state->runtime.window_command = linux_window_command;
    state->window = state->api.window_new(0);
    if (state->window == NULL) {
        snprintf(error, error_size, "could not create the GTK window");
        return 0;
    }
    ++state->group->open;
    state->api.signal_connect_data(state->window, "destroy",
                                  (void *)window_destroyed, state, NULL, 0);
    linux_set_panel_hints(state, design);
    state->scale = linux_monitor(state, 0).scale;
    GtkAllocation initial = linux_design_rect(state, 0);
    int width = initial.width;
    int height = initial.height;
    state->layout_width = width;
    state->layout_height = height;
    value = property(design, "title");
    state->api.window_set_title(state->window,
        value == NULL ? program->window.name : value->text_value);
    value = property(design, "titleBar");
    int custom = value && value->text_value && !strcmp(value->text_value, "custom");
    if (custom && state->edge != EDGE_NONE) {
        /* A panel must abut the edge without a client-side shadow gutter. */
        state->api.window_set_decorated(state->window, 0);
    } else if (custom) {
        /* A hidden GTK client-side title widget retains the compositor's
         * shadow and GTK's native resize grips around the full content. */
        GtkWidget *empty = state->api.fixed_new();
        state->api.widget_set_no_show_all(empty, 1);
        state->api.window_set_titlebar(state->window, empty);
        state->api.widget_set_visible(empty, 0);
    }
    state->api.window_set_default_size(state->window, width, height);
    value = property(design, "scalable");
    state->api.window_set_resizable(state->window,
                                   value == NULL || value->status_value);
    if (state->edge == EDGE_NONE && !property(design, "monitor"))
        state->api.window_set_position(state->window, 1);
    position_window_from_design(state);
    value = property(design, "icon");
    state->icon_path = gtk_application_icon(&state->api, state->window,
        project_root, program->project_id,
        value == NULL ? NULL : value->text_value);
    state->scrolled = state->api.scrolled_window_new(NULL, NULL);
    state->fixed = state->api.fixed_new();
    if (state->scrolled == NULL || state->fixed == NULL) {
        snprintf(error, error_size,
                 "could not create the responsive window layout");
        return 0;
    }
    /* A NEVER policy pins the minimum window width to the widest previous
     * allocation of the fixed document, preventing restore after maximize. */
    /* Edge panels may be shorter than GTK's minimum scrollbar length.
     * EXTERNAL keeps clipping without imposing that minimum on either axis. */
    int policy = state->edge == EDGE_NONE ? 1 /* AUTOMATIC */ : 3 /* EXTERNAL */;
    state->api.scrolled_window_set_policy(state->scrolled, policy, policy);
    if (state->edge != EDGE_NONE)
        state->api.widget_set_size_request(state->scrolled, 1, 1);
    state->api.widget_set_name(state->fixed, "zsharp-window-background");
    state->api.signal_connect_data(state->fixed, "draw",
        (void *)draw_fixed_background, &state->api, NULL, 0);
    state->api.container_add(state->scrolled, state->fixed);
    state->api.container_add(state->window, state->scrolled);
    value = property(design, "background");
    if (value != NULL && !apply_css(state, state->fixed,
                                    &state->background_css,
                                    "#zsharp-window-background",
                                    value->text_value,
                                    error, error_size)) {
        return 0;
    }
    state->api.signal_connect_data(state->scrolled, "size-allocate",
                                  (void *)window_allocated, state, NULL, 0);
    if (!create_controls(state, width, height, error, error_size)) return 0;
    if (state->edge != EDGE_NONE || property(design, "monitor")) {
        state->monitor_signal = state->api.signal_connect_data(state->api.screen_get_default(),
            "monitors-changed", (void *)linux_monitors_changed, state, NULL, 0);
    }
    if (state->edge != EDGE_NONE) {
        state->api.signal_connect_data(state->window, "map-event",
            (void *)linux_panel_configured, state, NULL, 0);
        state->api.signal_connect_data(state->window, "configure-event",
            (void *)linux_panel_configured, state, NULL, 0);
        state->api.signal_connect_data(state->window, "window-state-event",
            (void *)linux_panel_configured, state, NULL, 0);
        state->api.signal_connect_data(state->window, "unmap",
            (void *)linux_panel_unmapped, state, NULL, 0);
    }
    for (size_t i = 0; i < state->control_count; i++) {
        if (!zsharp_window_draggable(&program->window, state->controls[i].element)) continue;
        state->press = state->api.gesture_multi_press_new(state->scrolled);
        state->drag = state->api.gesture_drag_new(state->scrolled);
        state->api.event_controller_set_propagation_phase(state->press, 1 /* GTK_PHASE_CAPTURE */);
        state->api.event_controller_set_propagation_phase(state->drag, 1);
        state->api.gesture_group(state->press, state->drag);
        state->api.signal_connect_data(state->press, "pressed",
                                      (void *)linux_frame_press, state, NULL, 0);
        state->api.signal_connect_data(state->drag, "drag-update",
                                      (void *)linux_frame_drag, state, NULL, 0);
        break;
    }
    return 1;
}

static void linux_release_window(LinuxWindowState *state) {
    if (state->background_css != NULL && state->api.object_unref != NULL)
        state->api.object_unref(state->background_css);
    {
        size_t index;
        for (index = 0; index < state->control_count; index++) {
            if (state->controls[index].css_provider != NULL &&
                state->api.object_unref != NULL)
                state->api.object_unref(state->controls[index].css_provider);
            if (state->controls[index].zss_provider != NULL &&
                state->api.object_unref != NULL)
                state->api.object_unref(state->controls[index].zss_provider);
        }
    }
    free(state->controls);
    free(state->icon_path);
}

static int linux_pending(LinuxWindowGroup *group) {
    for (size_t i = 0; i < group->count; ++i)
        if (__atomic_load_n(&group->windows[i].pending_requests, __ATOMIC_ACQUIRE)) return 1;
    return 0;
}

int zsharp_window_run_group(ZSharpWindowEntry *entries, size_t count,
                            const char *project_root, ZSharpWindowCallback callback,
                            void *user_data, char *error, size_t error_size) {
    LinuxWindowGroup group = {.count = count};
    GtkApi api;
    int result = 0;
    int started = 0;
    if (getenv("ZSHARP_WINDOW_FORCE_FAILURE") != NULL) {
        snprintf(error, error_size, "forced window launch failure");
        return 0;
    }
    if (!entries || !count || !entries[0].program) {
        snprintf(error, error_size, "a window application needs a startup window");
        return 0;
    }
    if (!gtk_api_load(&api, error, error_size)) {
        gtk_api_close(&api);
        return 0;
    }
    ZSharpProgram *startup = entries[0].program;
    ZSharpUIElement *design = design_element(&startup->window);
    ZSharpUIProperty *title = design ? property(design, "title") : NULL;
    gtk_application_identity(&api, startup->project_id,
        title ? title->text_value : startup->window.name);
    if (!api.init_check(NULL, NULL)) {
        gtk_api_close(&api);
        snprintf(error, error_size,
                 "GTK 3 is installed, but no Linux desktop display is available");
        return 0;
    }
    gtk_application_window_class(&api, startup->project_id);
    group.windows = calloc(count, sizeof(*group.windows));
    if (!group.windows) {
        gtk_api_close(&api);
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (size_t i = 0; i < count; ++i) {
        LinuxWindowState *state = &group.windows[i];
        state->api = api;
        state->group = &group;
        if (!entries[i].program || !linux_create_window(state, entries[i].program,
                project_root, callback, user_data, error, error_size)) goto finish;
        entries[i].runtime = &state->runtime;
    }
    const char *autoclose = getenv("ZSHARP_WINDOW_AUTOCLOSE_MS");
    unsigned long milliseconds = autoclose ? strtoul(autoclose, NULL, 10) : 0;
    for (size_t i = 0; i < count; ++i) {
        LinuxWindowState *state = &group.windows[i];
        api.widget_show_all(state->window);
        if (milliseconds > 0 && milliseconds <= 0xfffffffful)
            state->autoclose_id = api.timeout_add((unsigned int)milliseconds, autoclose_window, state);
    }
    started = 1;
    if (!getenv("ZSHARP_DISABLE_PROJECT_STARTS") &&
        !callback(user_data, ZSHARP_WINDOW_PROJECT_STARTS, entries[0].runtime,
                  error, error_size)) goto finish;
    group.running = 1;
    if (group.open) api.main_loop();
    group.running = 0;
    result = 1;

finish:
    /* Reject further worker requests before draining the ones queued
     * during the last close. Joining workers first could deadlock GTK. */
    for (size_t i = 0; i < count; ++i)
        __atomic_store_n(&group.windows[i].closing, 1, __ATOMIC_RELEASE);
    /* An in-flight submission can observe closing and decrement the count
     * without posting an event, so never block waiting for that event. */
    while (linux_pending(&group)) {
        if (api.events_pending()) api.main_iteration_do(0);
        else nanosleep(&(struct timespec){0, 1000000L}, NULL);
    }
    if (started) {
        char ignored[512] = {0};
        if (!callback(user_data, ZSHARP_WINDOW_TASKS_STOP, entries[0].runtime,
                      result ? error : ignored, result ? error_size : sizeof(ignored))) result = 0;
    }
    for (size_t i = 0; i < count; ++i) {
        LinuxWindowState *state = &group.windows[i];
        if (state->window) api.widget_destroy(state->window);
        entries[i].runtime = NULL;
        linux_release_window(state);
    }
    free(group.windows);
    gtk_api_close(&api);
    return result;
}

int zsharp_window_run(ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size) {
    ZSharpWindowEntry entry = {.program = program};
    return zsharp_window_run_group(&entry, 1, project_root, callback,
                                   user_data, error, error_size);
}

int zsharp_window_show_hub(const char *headline, const char *reason,
                           char *error, size_t error_size) {
    GtkApi api;
    GtkWidget *dialog;
    char *message;
    size_t a = strlen(headline == NULL ? "Z# Hub" : headline);
    size_t b = strlen(reason == NULL ? "" : reason);
    if (!gtk_api_load(&api, error, error_size)) return 0;
    gtk_application_identity(&api, "zsharp-hub", "Z# Hub");
    if (!api.init_check(NULL, NULL)) {
        gtk_api_close(&api);
        snprintf(error, error_size, "no Linux desktop display is available");
        return 0;
    }
    gtk_application_window_class(&api, "zsharp-hub");
    message = (char *)malloc(a + b + 4);
    if (message == NULL) {
        gtk_api_close(&api);
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    snprintf(message, a + b + 4, b == 0 ? "%s" : "%s\n\n%s",
             headline == NULL ? "Z# Hub" : headline,
             reason == NULL ? "" : reason);
    dialog = api.message_dialog_new(NULL, 0, 0, 2, "%s", message);
    free(message);
    if (dialog == NULL) {
        gtk_api_close(&api);
        snprintf(error, error_size, "could not create the Z# Hub window");
        return 0;
    }
    api.window_set_title(dialog, "Z# Hub");
    {
        char *icon = gtk_application_icon(&api, dialog, NULL,
                                           "zsharp-hub", NULL);
        free(icon);
    }
    api.dialog_run(dialog);
    api.widget_destroy(dialog);
    gtk_api_close(&api);
    return 1;
}

#endif
