// The delete button of the level detail view, as BetterSongList's on modded PC (SongDeleteButton, 0.4.2): a trash
// icon left of Practice that deletes a custom level's folder after asking, then reloads the Custom Levels list.
//
// Built as BetterSongList does: after StandardLevelDetailView.RefreshContent, once per view, copy the Practice button
// next to it (first sibling, LayoutElement minWidth 12), replace its text with an "Icon" GameObject holding an
// HMUI.ImageView (scale 0.69, the text's color, skew 0.2, material "UINoGlow", the game's own sprite "DeleteIcon"), and
// destroy the text. Every RefreshContent sets it interactable for custom levels only.
//
// The prompt is the game's SimpleDialogPromptViewController of the Solo flow (the one its 360° notice uses), answered
// through a delegate made by bridge_new_delegate. Main thread only.

#include "deletebutton.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "levels.h"
#include "library.h"
#include "fsys.h"
#include "log.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

#define BUTTON_NAME "CustomMapsDeleteButton"

// Fields (2.04 dump).
#define DETAIL_PRACTICE_BUTTON 0x30  // StandardLevelDetailView._practiceButton
#define DETAIL_LEVEL           0xE8  // StandardLevelDetailView._beatmapLevel
#define LEVEL_ID               0x18  // BeatmapLevel.levelID
#define LEVEL_SONG_NAME        0x20  // BeatmapLevel.songName
#define FLOW_ACTIVATED         0xA2  // FlowCoordinator._isActivated
#define SOLO_DIALOG            0x110 // SinglePlayerLevelSelectionFlowCoordinator._safeAreaFocusedSimpleDialogPromptViewController
#define IMAGEVIEW_SKEW         0x130 // HMUI.ImageView._skew

// Unity methods by their 2.04 dump address (overloads with the same arity).
#define RVA_OBJECT_GET_NAME           0x02E69820
#define RVA_OBJECT_SET_NAME           0x02E69920
#define RVA_OBJECT_INSTANTIATE_PARENT 0x02E6A9C0 // Instantiate(Object, Transform)
#define RVA_OBJECT_DESTROY_IMMEDIATE  0x02E6AF30
#define RVA_GO_CTOR_NAME              0x02E641E0 // GameObject(string)
#define RVA_GO_GET_COMPONENT          0x02E5D5C0 // GetComponent(Type)
#define RVA_GO_GET_COMPONENT_CHILD    0x02E62F20 // GetComponentInChildren(Type)
#define RVA_GO_GET_COMPONENTS_CHILD   0x02E630F0 // GetComponentsInChildren(Type)
#define RVA_GO_ADD_COMPONENT          0x02E63850
#define RVA_GO_GET_TRANSFORM          0x02E63AB0
#define RVA_COMP_GET_GAMEOBJECT       0x02E5D4E0
#define RVA_COMP_GET_TRANSFORM        0x02E5D490
#define RVA_TRANSFORM_FIND            0x02E79FB0
#define RVA_TRANSFORM_SET_PARENT2     0x02E760D0 // SetParent(Transform, bool)
#define RVA_TRANSFORM_SET_SCALE       0x02E75D40 // set_localScale
#define RVA_TRANSFORM_FIRST_SIBLING   0x02E79D80
#define RVA_RESOURCES_FIND_ALL        0x02E5AED0 // Resources.FindObjectsOfTypeAll(Type)
#define RVA_GRAPHIC_GET_COLOR         0x02F87020
#define RVA_GRAPHIC_SET_COLOR         0x02F87030
#define RVA_GRAPHIC_SET_MATERIAL      0x02F89800
#define RVA_IMAGE_SET_SPRITE          0x02F78B20
#define RVA_LAYOUT_SET_MIN_WIDTH      0x031968C0

typedef struct { float x, y, z; } Vec3;

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    g_err[0] = 0;
    if (!m) {
        snprintf(g_err, sizeof(g_err), "method not found");
        LOG("delete: %s: method not found", what);
        return NULL;
    }
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("delete: %s threw: %.500s", what, g_err);
    return r;
}

static struct {
    int tried, ok;
    const MethodInfo *get_name, *set_name, *instantiate_parent, *destroy_immediate, *go_ctor, *get_component,
        *get_component_child, *get_components_child, *add_component, *go_transform, *comp_gameobject, *comp_transform,
        *find, *get_parent, *set_parent, *set_scale, *first_sibling, *find_all, *get_color, *set_color, *set_material,
        *set_sprite, *set_min_width, *alive, *on_click, *add_listener, *set_interactable, *init2, *init1, *present,
        *dismiss;
    Il2CppClass *go_class, *unity_action, *int_action;
    Il2CppObject *t_text, *t_image_view, *t_layout, *t_sprite, *t_material, *t_button, *t_solo, *t_localized,
        *t_hover, *t_localized_hover;
} U;

static const MethodInfo *rva(const char *ns, const char *klass, uint32_t addr)
{
    const MethodInfo *m = bridge_find_method_rva(NULL, ns, klass, addr);
    if (!m)
        LOG("delete: %s.%s @0x%x not found", ns, klass, addr);
    return m;
}

static const MethodInfo *named(const char *ns, const char *klass, const char *method, int argc)
{
    const MethodInfo *m = bridge_find_method(NULL, ns, klass, method, argc);
    if (!m)
        LOG("delete: %s.%s::%s/%d not found", ns, klass, method, argc);
    return m;
}

static Il2CppObject *type_of(const char *ns, const char *klass)
{
    Il2CppClass *k = bridge_find_class(NULL, ns, klass);
    if (!k)
        LOG("delete: class %s.%s not found", ns, klass);
    return k ? bridge_type_object(k) : NULL;
}

static int resolve(void)
{
    if (U.tried)
        return U.ok;
    U.tried = 1;
    U.get_name = rva("UnityEngine", "Object", RVA_OBJECT_GET_NAME);
    U.set_name = rva("UnityEngine", "Object", RVA_OBJECT_SET_NAME);
    U.instantiate_parent = rva("UnityEngine", "Object", RVA_OBJECT_INSTANTIATE_PARENT);
    U.destroy_immediate = rva("UnityEngine", "Object", RVA_OBJECT_DESTROY_IMMEDIATE);
    U.alive = named("UnityEngine", "Object", "op_Implicit", 1);
    U.go_ctor = rva("UnityEngine", "GameObject", RVA_GO_CTOR_NAME);
    U.get_component = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    U.get_component_child = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT_CHILD);
    U.get_components_child = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENTS_CHILD);
    U.add_component = rva("UnityEngine", "GameObject", RVA_GO_ADD_COMPONENT);
    U.go_transform = rva("UnityEngine", "GameObject", RVA_GO_GET_TRANSFORM);
    U.comp_gameobject = rva("UnityEngine", "Component", RVA_COMP_GET_GAMEOBJECT);
    U.comp_transform = rva("UnityEngine", "Component", RVA_COMP_GET_TRANSFORM);
    U.find = rva("UnityEngine", "Transform", RVA_TRANSFORM_FIND);
    U.get_parent = named("UnityEngine", "Transform", "get_parent", 0);
    U.set_parent = rva("UnityEngine", "Transform", RVA_TRANSFORM_SET_PARENT2);
    U.set_scale = rva("UnityEngine", "Transform", RVA_TRANSFORM_SET_SCALE);
    U.first_sibling = rva("UnityEngine", "Transform", RVA_TRANSFORM_FIRST_SIBLING);
    U.find_all = rva("UnityEngine", "Resources", RVA_RESOURCES_FIND_ALL);
    U.get_color = rva("UnityEngine.UI", "Graphic", RVA_GRAPHIC_GET_COLOR);
    U.set_color = rva("UnityEngine.UI", "Graphic", RVA_GRAPHIC_SET_COLOR);
    U.set_material = rva("UnityEngine.UI", "Graphic", RVA_GRAPHIC_SET_MATERIAL);
    U.set_sprite = rva("UnityEngine.UI", "Image", RVA_IMAGE_SET_SPRITE);
    U.set_min_width = rva("UnityEngine.UI", "LayoutElement", RVA_LAYOUT_SET_MIN_WIDTH);
    U.on_click = named("UnityEngine.UI", "Button", "get_onClick", 0);
    U.add_listener = named("UnityEngine.Events", "UnityEvent", "AddListener", 1);
    U.set_interactable = named("UnityEngine.UI", "Selectable", "set_interactable", 1);
    U.init2 = named("", "SimpleDialogPromptViewController", "Init", 5);
    U.init1 = named("", "SimpleDialogPromptViewController", "Init", 4);
    U.present = named("HMUI", "FlowCoordinator", "PresentViewController", 4);
    U.dismiss = named("HMUI", "FlowCoordinator", "DismissViewController", 4);
    U.go_class = bridge_find_class(NULL, "UnityEngine", "GameObject");
    U.unity_action = bridge_find_class(NULL, "UnityEngine.Events", "UnityAction");
    Il2CppClass *dialog = bridge_find_class(NULL, "", "SimpleDialogPromptViewController");
    FieldInfo *f = dialog ? il2cpp.class_get_field_from_name(dialog, "_didFinishAction") : NULL;
    U.int_action = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL; // Action<int>
    U.t_text = type_of("TMPro", "TMP_Text");
    U.t_image_view = type_of("HMUI", "ImageView");
    U.t_layout = type_of("UnityEngine.UI", "LayoutElement");
    U.t_sprite = type_of("UnityEngine", "Sprite");
    U.t_material = type_of("UnityEngine", "Material");
    U.t_button = type_of("UnityEngine.UI", "Button");
    U.t_solo = type_of("", "SinglePlayerLevelSelectionFlowCoordinator");
    U.t_localized = type_of("BGLib.Polyglot", "LocalizedTextMeshProUGUI");
    U.t_hover = type_of("HMUI", "HoverHint");
    U.t_localized_hover = type_of("", "LocalizedHoverHint");
    U.ok = U.get_name && U.set_name && U.instantiate_parent && U.destroy_immediate && U.alive && U.go_ctor &&
           U.get_component && U.get_component_child && U.get_components_child && U.add_component && U.go_transform &&
           U.comp_gameobject && U.comp_transform && U.find && U.get_parent && U.set_parent && U.set_scale &&
           U.first_sibling && U.find_all && U.get_color && U.set_color && U.set_material && U.set_sprite &&
           U.set_min_width && U.on_click && U.add_listener && U.set_interactable && U.init2 && U.init1 && U.present &&
           U.dismiss && U.go_class && U.unity_action && U.int_action && U.t_text && U.t_image_view && U.t_layout &&
           U.t_sprite && U.t_material && U.t_button && U.t_solo;
    LOG("delete: game methods %s", U.ok ? "found" : "missing: no delete button");
    return U.ok;
}

// --- Helpers --------------------------------------------------------------------------------------------------

static int alive(void *obj)
{
    if (!obj)
        return 0;
    void *args[1] = {obj};
    Il2CppObject *r = call("Object.op_Implicit", U.alive, NULL, args);
    return r && *(uint8_t *)il2cpp.object_unbox(r);
}

static Il2CppString *str(const char *s) { return il2cpp.string_new(s); }

static int name_is(void *obj, const char *name)
{
    Il2CppString *n = (Il2CppString *)call("Object.get_name", U.get_name, obj, NULL);
    char buf[128];
    return n && strcmp(bridge_string_ascii(n, buf, sizeof(buf)), name) == 0;
}

// The first loaded object of a type with this name, or NULL.
static void *find_named(Il2CppObject *type, const char *name)
{
    void *args[1] = {type};
    Il2CppArray *all = (Il2CppArray *)call("Resources.FindObjectsOfTypeAll", U.find_all, NULL, args);
    if (!all)
        return NULL;
    void **items = bridge_array_data(all);
    for (uintptr_t i = 0; i < il2cpp.array_length(all); i++)
        if (items[i] && name_is(items[i], name))
            return items[i];
    return NULL;
}

static void *gameobject_of(void *component) { return call("Component.get_gameObject", U.comp_gameobject, component, NULL); }
static void *transform_of(void *component) { return call("Component.get_transform", U.comp_transform, component, NULL); }

static void *component(void *go, Il2CppObject *type, int in_children)
{
    void *args[1] = {type};
    return in_children ? call("GameObject.GetComponentInChildren", U.get_component_child, go, args)
                       : call("GameObject.GetComponent", U.get_component, go, args);
}

static void destroy_components(void *go, Il2CppObject *type)
{
    if (!type)
        return;
    for (int i = 0; i < 8; i++) {
        void *c = component(go, type, 1);
        if (!c)
            return;
        void *args[1] = {c};
        call("Object.DestroyImmediate", U.destroy_immediate, NULL, args);
    }
}

static void set_interactable(void *button, int on)
{
    uint8_t v = on ? 1 : 0;
    void *args[1] = {&v};
    call("Selectable.set_interactable", U.set_interactable, button, args);
}

// --- The prompt and the deletion ---------------------------------------------------------------------------------

static void *g_prompt_flow;    // the Solo flow coordinator showing our dialog
static char g_prompt_folder[256];
static char g_prompt_song[128];
static uint32_t g_prompt_root; // keeps the flow's delegate alive while the dialog is up
static int g_prompt_info;      // the dialog only informs (an error): its one button closes it

static void *active_solo_flow(void)
{
    void *args[1] = {U.t_solo};
    Il2CppArray *all = (Il2CppArray *)call("Resources.FindObjectsOfTypeAll", U.find_all, NULL, args);
    if (!all)
        return NULL;
    void **items = bridge_array_data(all);
    for (uintptr_t i = 0; i < il2cpp.array_length(all); i++)
        if (items[i] && AT(items[i], FLOW_ACTIVATED, uint8_t))
            return items[i];
    return NULL;
}

static void on_answer(void *context, int32_t button, const MethodInfo *method);

static void show_dialog(void *flow, const char *title, const char *message, const char *ok, const char *cancel)
{
    void *dialog = AT(flow, SOLO_DIALOG, void *);
    Il2CppObject *action = dialog ? bridge_new_delegate(U.int_action, (void *)on_answer, NULL) : NULL;
    if (!action)
        return;
    if (cancel) {
        void *args[5] = {str(title), str(message), str(ok), str(cancel), action};
        call("SimpleDialogPromptViewController.Init", U.init2, dialog, args);
    } else {
        void *args[4] = {str(title), str(message), str(ok), action};
        call("SimpleDialogPromptViewController.Init", U.init1, dialog, args);
    }
    if (g_err[0])
        return;
    if (g_prompt_root)
        il2cpp.gchandle_free(g_prompt_root);
    g_prompt_root = il2cpp.gchandle_new(action, false);
    g_prompt_flow = flow;
    g_prompt_info = cancel == NULL;
    int32_t horizontal = 0;
    uint8_t immediately = 0;
    void *present_args[4] = {dialog, NULL, &horizontal, &immediately};
    call("FlowCoordinator.PresentViewController", U.present, flow, present_args);
}

static void on_answer(void *context, int32_t button, const MethodInfo *method)
{
    void *flow = g_prompt_flow;
    if (!flow)
        return;
    g_prompt_flow = NULL;
    int32_t horizontal = 0;
    uint8_t immediately = 0;
    void *dismiss_args[4] = {AT(flow, SOLO_DIALOG, void *), &horizontal, NULL, &immediately};
    call("FlowCoordinator.DismissViewController", U.dismiss, flow, dismiss_args);
    if (g_prompt_info || button != 0) {
        if (!g_prompt_info)
            LOG("delete: %s: cancelled", g_prompt_folder);
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", CM_LEVELS_DIR, g_prompt_folder);
    if (fs_remove_tree(path) != 0) {
        LOG("delete: %s: couldn't delete the folder", g_prompt_folder);
        char message[256];
        snprintf(message, sizeof(message), "Deleting \"%s\" failed.", g_prompt_song);
        show_dialog(flow, "Delete map", message, "OK", NULL);
        levels_request_reload("delete failed, partly deleted?");
        return;
    }
    LOG("delete: %s: deleted", g_prompt_folder);
    levels_request_reload("map deleted");
}

static void on_click(void *context, const MethodInfo *method)
{
    void *view = context; // the StandardLevelDetailView: our button's parent keeps it alive
    void *level = alive(view) ? AT(view, DETAIL_LEVEL, void *) : NULL;
    if (!level)
        return;
    char folder[256];
    if (levels_map_folder(AT(level, LEVEL_ID, Il2CppString *), folder, sizeof(folder)) != 0 || !folder[0] ||
        strchr(folder, '/') || strcmp(folder, ".") == 0 || strcmp(folder, "..") == 0) {
        LOG("delete: the selected level isn't a custom level in the list");
        return;
    }
    void *flow = active_solo_flow();
    if (!flow) {
        LOG("delete: no Solo level selection to ask from");
        return;
    }
    snprintf(g_prompt_folder, sizeof(g_prompt_folder), "%s", folder);
    Il2CppString *song = AT(level, LEVEL_SONG_NAME, Il2CppString *);
    char name[128] = "";
    if (song)
        bridge_string_utf8(song, name, sizeof(name));
    snprintf(g_prompt_song, sizeof(g_prompt_song), "%s", name[0] ? name : folder);
    char message[320];
    snprintf(message, sizeof(message), "Do you really want to delete \"%s\"?", g_prompt_song);
    LOG("delete: %s: asking", folder);
    show_dialog(flow, "Delete map", message, "Delete", "Cancel");
}

// --- The button ---------------------------------------------------------------------------------------------

static void *find_button(void *practice_transform)
{
    void *parent = call("Transform.get_parent", U.get_parent, practice_transform, NULL);
    if (!parent)
        return NULL;
    void *args[1] = {str(BUTTON_NAME)};
    void *t = call("Transform.Find", U.find, parent, args);
    return t ? component(gameobject_of(t), U.t_button, 0) : NULL;
}

static void *make_button(void *view, void *practice)
{
    void *practice_go = gameobject_of(practice);
    void *practice_t = transform_of(practice);
    void *parent = practice_t ? call("Transform.get_parent", U.get_parent, practice_t, NULL) : NULL;
    if (!practice_go || !parent)
        return NULL;
    void *inst_args[2] = {practice_go, parent};
    void *go = call("Object.Instantiate", U.instantiate_parent, NULL, inst_args);
    if (!go)
        return NULL;
    void *name_args[1] = {str(BUTTON_NAME)};
    call("Object.set_name", U.set_name, go, name_args);
    destroy_components(go, U.t_localized);
    destroy_components(go, U.t_localized_hover);
    destroy_components(go, U.t_hover);
    void *button = component(go, U.t_button, 0);
    if (!button)
        return NULL;

    // Last LayoutElement: minWidth 12. First sibling: left of Practice.
    void *layout_args[1] = {U.t_layout};
    Il2CppArray *layouts = (Il2CppArray *)call("GameObject.GetComponentsInChildren", U.get_components_child, go, layout_args);
    if (layouts && il2cpp.array_length(layouts)) {
        float w = 12.0f;
        void *args[1] = {&w};
        call("LayoutElement.set_minWidth", U.set_min_width, bridge_array_data(layouts)[il2cpp.array_length(layouts) - 1], args);
    }
    call("Transform.SetAsFirstSibling", U.first_sibling, call("GameObject.get_transform", U.go_transform, go, NULL), NULL);

    // The text becomes an icon.
    void *text = component(go, U.t_text, 1);
    if (text) {
        void *text_t = transform_of(text);
        void *text_parent = text_t ? call("Transform.get_parent", U.get_parent, text_t, NULL) : NULL;
        Il2CppObject *color = call("Graphic.get_color", U.get_color, text, NULL);
        void *icon = il2cpp.object_new(U.go_class);
        void *ctor_args[1] = {str("Icon")};
        if (icon)
            call("GameObject..ctor", U.go_ctor, icon, ctor_args);
        void *add_args[1] = {U.t_image_view};
        void *image = icon && !g_err[0] ? call("GameObject.AddComponent", U.add_component, icon, add_args) : NULL;
        if (image && text_parent) {
            void *icon_t = call("GameObject.get_transform", U.go_transform, icon, NULL);
            uint8_t stays = 0;
            void *parent_args[2] = {text_parent, &stays};
            call("Transform.SetParent", U.set_parent, icon_t, parent_args);
            Vec3 scale = {0.69f, 0.69f, 0.69f};
            void *scale_args[1] = {&scale};
            call("Transform.set_localScale", U.set_scale, icon_t, scale_args);
            AT(image, IMAGEVIEW_SKEW, float) = 0.2f;
            if (color) {
                void *color_args[1] = {il2cpp.object_unbox(color)};
                call("Graphic.set_color", U.set_color, image, color_args);
            }
            void *material = find_named(U.t_material, "UINoGlow");
            if (material) {
                void *args[1] = {material};
                call("Graphic.set_material", U.set_material, image, args);
            }
            void *sprite = find_named(U.t_sprite, "DeleteIcon");
            if (sprite) {
                void *args[1] = {sprite};
                call("Image.set_sprite", U.set_sprite, image, args);
            } else {
                LOG("delete: sprite DeleteIcon not found");
            }
            void *destroy_args[1] = {gameobject_of(text)};
            call("Object.DestroyImmediate", U.destroy_immediate, NULL, destroy_args);
        }
    }

    Il2CppObject *action = bridge_new_delegate(U.unity_action, (void *)on_click, view);
    Il2CppObject *event = call("Button.get_onClick", U.on_click, button, NULL);
    if (!action || !event)
        return NULL;
    void *listener_args[1] = {action};
    call("UnityEvent.AddListener", U.add_listener, event, listener_args);
    LOG("delete: button added to a level detail view");
    return button;
}

typedef void (*refresh_fn)(void *self, const MethodInfo *mi);
static refresh_fn orig_refresh;

static void hook_refresh(void *self, const MethodInfo *mi)
{
    orig_refresh(self, mi);
    if (!resolve())
        return;
    void *practice = AT(self, DETAIL_PRACTICE_BUTTON, void *);
    void *practice_t = practice ? transform_of(practice) : NULL;
    if (!practice_t)
        return;
    void *button = find_button(practice_t);
    if (!button)
        button = make_button(self, practice);
    if (!button)
        return;
    void *level = AT(self, DETAIL_LEVEL, void *);
    char folder[256];
    set_interactable(button, level && levels_map_folder(AT(level, LEVEL_ID, Il2CppString *), folder, sizeof(folder)) == 0);
}

int deletebutton_install_hooks(void)
{
    uintptr_t addr = bridge_method_addr(NULL, "", "StandardLevelDetailView", "RefreshContent", 0);
    return addr && hook_install("StandardLevelDetailView::RefreshContent", addr, (void *)hook_refresh, (void **)&orig_refresh)
               ? 0
               : 1;
}
