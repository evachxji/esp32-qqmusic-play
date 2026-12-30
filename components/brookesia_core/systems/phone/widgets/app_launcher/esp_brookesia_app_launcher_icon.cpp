/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_brookesia_systems_internal.h"
#include "esp_log.h"
#if !ESP_BROOKESIA_PHONE_APP_LAUNCHER_ENABLE_DEBUG_LOG
#   define ESP_BROOKESIA_UTILS_DISABLE_DEBUG_LOG
#endif
#include "phone/private/esp_brookesia_phone_utils.hpp"
#include "esp_brookesia_app_launcher_icon.hpp"

using namespace std;
using namespace esp_brookesia::gui;

namespace esp_brookesia::systems::phone {

AppLauncherIcon::AppLauncherIcon(base::Context &core, const Info &info, const Data &data):
    _system_context(core),
    _info(info),
    _data(data),
    _flags{},
    _image_default_zoom(LV_SCALE_NONE),
    _image_press_zoom(LV_SCALE_NONE),
    _press_start_x(0),
    _press_start_y(0),
    _main_obj(nullptr),
    _icon_main_obj(nullptr),
    _icon_image_obj(nullptr),
    _name_label(nullptr),
    _hit_obj(nullptr)
{
}

AppLauncherIcon::~AppLauncherIcon()
{
    ESP_UTILS_LOGD("Destroy(@0x%p)", this);
    if (!del()) {
        ESP_UTILS_LOGE("Delete failed");
    }
}

bool AppLauncherIcon::begin(lv_obj_t *parent)
{
    gui::LvObjSharedPtr main_obj = nullptr;
    gui::LvObjSharedPtr icon_main_obj = nullptr;
    gui::LvObjSharedPtr icon_image_obj = nullptr;
    gui::LvObjSharedPtr name_label = nullptr;
    gui::LvObjSharedPtr hit_obj = nullptr;
    uint32_t slot_index = 0;

    ESP_UTILS_LOGD("Begin(%d: @0x%p)", _info.id, this);
    ESP_UTILS_CHECK_NULL_RETURN(parent, false, "Invalid parent object");
    /* Each icon adds 2 children to page_obj: main_obj and hit_obj. */
    slot_index = lv_obj_get_child_count(parent) / 2;
    ESP_UTILS_CHECK_NULL_RETURN(_info.name, false, "Invalid name");
    ESP_UTILS_CHECK_NULL_RETURN(_info.image.resource, false, "Invalid image resource");
    ESP_UTILS_CHECK_FALSE_RETURN(!checkInitialized(), false, "Initialized");

    /* Create objects */
    // Main
    main_obj = ESP_BROOKESIA_LV_OBJ(obj, parent);
    ESP_UTILS_CHECK_NULL_RETURN(main_obj, false, "Create main_obj failed");
    // Icon
    icon_main_obj = ESP_BROOKESIA_LV_OBJ(obj, main_obj.get());
    ESP_UTILS_CHECK_NULL_RETURN(icon_main_obj.get(), false, "Create icon_main_obj failed");
    // Image
    icon_image_obj = ESP_BROOKESIA_LV_OBJ(img, icon_main_obj.get());
    ESP_UTILS_CHECK_NULL_RETURN(icon_image_obj, false, "Create icon_image_obj failed");
    // Name
    name_label = ESP_BROOKESIA_LV_OBJ(label, main_obj.get());
    ESP_UTILS_CHECK_NULL_RETURN(name_label, false, "Create name_label failed");
    hit_obj = ESP_BROOKESIA_LV_OBJ(obj, parent);
    ESP_UTILS_CHECK_NULL_RETURN(hit_obj, false, "Create hit_obj failed");

    /* Setup objects style */
    // Main
    lv_obj_add_style(main_obj.get(), _system_context.getDisplay().getCoreContainerStyle(), 0);
    lv_obj_set_flex_flow(main_obj.get(), LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(main_obj.get(), LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(main_obj.get(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(main_obj.get(), LV_OBJ_FLAG_EVENT_BUBBLE);
    // Icon
    lv_obj_add_style(icon_main_obj.get(), _system_context.getDisplay().getCoreContainerStyle(), 0);
    lv_obj_clear_flag(icon_main_obj.get(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(icon_main_obj.get(), LV_OBJ_FLAG_EVENT_BUBBLE);
    // Image
    lv_obj_add_style(icon_image_obj.get(), _system_context.getDisplay().getCoreContainerStyle(), 0);
    lv_obj_center(icon_image_obj.get());
    lv_img_set_src(icon_image_obj.get(), _info.image.resource);
    lv_obj_set_style_img_recolor(icon_image_obj.get(), lv_color_hex(_info.image.recolor.color), 0);
    lv_obj_set_style_img_recolor_opa(icon_image_obj.get(), _info.image.recolor.opacity, 0);
    // lv_obj_set_size(icon_image_obj.get(), LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_image_set_inner_align(icon_image_obj.get(), LV_IMAGE_ALIGN_CENTER);
    lv_obj_clear_flag(icon_image_obj.get(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(icon_image_obj.get(), LV_OBJ_FLAG_PRESS_LOCK);
    // Name
    lv_obj_add_style(name_label.get(), _system_context.getDisplay().getCoreContainerStyle(), 0);
    lv_label_set_text_static(name_label.get(), _info.name);
    // Transparent half-screen hit zone (includes icon, label and surrounding margin)
    lv_obj_remove_style_all(hit_obj.get());
    lv_obj_add_flag(hit_obj.get(), LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(hit_obj.get(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_update_layout(parent);
    const int32_t zone_w = lv_obj_get_width(parent) / 2;
    const int32_t zone_h = lv_obj_get_height(parent);
    lv_area_t parent_area = {}, content_area = {};
    lv_obj_get_coords(parent, &parent_area);
    lv_obj_get_content_coords(parent, &content_area);
    const int32_t zone_x = (int32_t)(slot_index % 2) * zone_w - (content_area.x1 - parent_area.x1);
    const int32_t zone_y = -(content_area.y1 - parent_area.y1);
    lv_obj_set_size(hit_obj.get(), zone_w, zone_h);
    lv_obj_set_pos(hit_obj.get(), zone_x, zone_y);
    lv_obj_update_layout(hit_obj.get());
    lv_area_t hit_area = {};
    lv_obj_get_coords(hit_obj.get(), &hit_area);
    ESP_LOGI("launcher_hit", "'%s' id=%d slot=%u hit=(%ld,%ld)-(%ld,%ld)", _info.name, _info.id, (unsigned)slot_index,
             (long)hit_area.x1, (long)hit_area.y1, (long)hit_area.x2, (long)hit_area.y2);
    lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_PRESSING, this);
    lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_PRESS_LOST, this);
    lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_RELEASED, this);
    lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_CLICKED, this);

    /* Save objects */
    _main_obj = main_obj;
    _icon_main_obj = icon_main_obj;
    _icon_image_obj = icon_image_obj;
    _name_label = name_label;
    _hit_obj = hit_obj;

    /* Update style */
    ESP_UTILS_CHECK_FALSE_GOTO(updateByNewData(), err, "Update object style failed");

    return true;

err:
    ESP_UTILS_CHECK_FALSE_RETURN(del(), false, "Delete icon failed");

    return false;
}

bool AppLauncherIcon::del(void)
{
    ESP_UTILS_LOGD("Delete(%d: @0x%p)", _info.id, this);

    if (!checkInitialized()) {
        return true;
    }

    _hit_obj.reset();
    _main_obj.reset();
    _icon_main_obj.reset();
    _icon_image_obj.reset();
    _name_label.reset();

    return true;
}

bool AppLauncherIcon::toggleClickable(bool clickable)
{
    ESP_UTILS_LOGD("Toggle clickable(%d: @0x%p)", _info.id, this);
    ESP_UTILS_CHECK_FALSE_RETURN(checkInitialized(), false, "Icon is not initialized");

    if (clickable) {
        lv_obj_add_flag(_hit_obj.get(), LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_clear_flag(_hit_obj.get(), LV_OBJ_FLAG_CLICKABLE);
    }
    _flags.is_click_disable = !clickable;

    return true;
}

bool AppLauncherIcon::updateByNewData(void)
{
    float h_factor = 0;
    float w_factor = 0;

    ESP_UTILS_LOGD("Update(%d: @0x%p)", _info.id, this);
    ESP_UTILS_CHECK_FALSE_RETURN(checkInitialized(), false, "Icon is not initialized");

    // Main
    lv_obj_set_size(_main_obj.get(), _data.main.size.width, _data.main.size.height);
    lv_obj_set_style_pad_row(_main_obj.get(), _data.main.layout_row_pad, 0);
    // Icon
    lv_obj_set_size(_icon_main_obj.get(), _data.image.default_size.width, _data.image.default_size.height);
    // Label
    lv_obj_set_style_text_font(_name_label.get(), (lv_font_t *)_data.label.text_font.font_resource, 0);
    lv_obj_set_style_text_color(_name_label.get(), lv_color_hex(_data.label.text_color.color), 0);
    lv_obj_set_style_text_opa(_name_label.get(), _data.label.text_color.opacity, 0);
    // Image
    // Calculate the multiple of the size between the target and the image.
    h_factor = (float)(_data.image.default_size.width) / ((lv_img_dsc_t *)_info.image.resource)->header.h;
    w_factor = (float)(_data.image.default_size.height) / ((lv_img_dsc_t *)_info.image.resource)->header.w;
    // Scale the image to a suitable size.
    // So you don’t have to consider the size of the source image.
    if (h_factor < w_factor) {
        _image_default_zoom = (int)(h_factor * LV_SCALE_NONE);
        lv_image_set_scale(_icon_image_obj.get(), _image_default_zoom);
    } else {
        _image_default_zoom = (int)(w_factor * LV_SCALE_NONE);
        lv_image_set_scale(_icon_image_obj.get(), _image_default_zoom);
    }
    lv_obj_set_size(_icon_image_obj.get(), _data.image.default_size.width, _data.image.default_size.height);
    lv_obj_refr_size(_icon_image_obj.get());
    // Calculate the multiple of the size between the target and the image.
    h_factor = (float)(_data.image.press_size.width) / ((lv_img_dsc_t *)_info.image.resource)->header.h;
    w_factor = (float)(_data.image.press_size.height) / ((lv_img_dsc_t *)_info.image.resource)->header.w;
    // Scale the image to a suitable size.
    // So you don’t have to consider the size of the source image.
    if (h_factor < w_factor) {
        _image_press_zoom = (int)(h_factor * LV_SCALE_NONE);
    } else {
        _image_press_zoom = (int)(w_factor * LV_SCALE_NONE);
    }

    return true;
}

void AppLauncherIcon::onIconTouchEventCallback(lv_event_t *event)
{
    AppLauncherIcon *icon = nullptr;
    lv_event_code_t event_code = _LV_EVENT_LAST;
    lv_obj_t *icon_image_obj = nullptr;
    base::Context::AppEventData app_event_data = {
        .type = base::Context::AppEventType::START,
    };

    ESP_UTILS_LOGD("Icon touch event callback");
    ESP_UTILS_CHECK_NULL_EXIT(event, "Invalid event object");

    icon = (AppLauncherIcon *)lv_event_get_user_data(event);
    event_code = lv_event_get_code(event);
    ESP_UTILS_CHECK_NULL_EXIT(icon, "Invalid icon");
    icon_image_obj = icon->_icon_image_obj.get();
    ESP_UTILS_CHECK_NULL_EXIT(icon_image_obj, "Invalid icon image");

    switch (event_code) {
    case LV_EVENT_CLICKED:
        ESP_UTILS_LOGD("Clicked");
        if (icon->_flags.is_pressed_losted || icon->_flags.is_click_disable || icon->_flags.is_dragged) {
            break;
        }
        app_event_data.id = icon->_info.id;
        ESP_UTILS_CHECK_FALSE_EXIT(icon->_system_context.sendAppEvent(&app_event_data), "Send app event failed");
        break;
    case LV_EVENT_PRESSED: {
        ESP_UTILS_LOGD("Pressed");
        icon->_flags.is_dragged = false;
        icon->_flags.is_pressed_losted = false;
        lv_indev_t *indev = lv_indev_active();
        lv_point_t point = {};
        if (indev) {
            lv_indev_get_point(indev, &point);
            icon->_press_start_x = point.x;
            icon->_press_start_y = point.y;
        }
        if (icon->_flags.is_click_disable) {
            break;
        }
        // Zoom out icon
        lv_image_set_scale(icon_image_obj, icon->_image_press_zoom);
        lv_obj_set_size(icon_image_obj, icon->_data.image.press_size.width, icon->_data.image.press_size.height);
        lv_obj_refr_size(icon_image_obj);
        break;
    }
    case LV_EVENT_PRESSING: {
        lv_indev_t *indev = lv_indev_active();
        lv_point_t point = {};
        if (indev) {
            lv_indev_get_point(indev, &point);
            const int32_t dx = point.x - icon->_press_start_x;
            const int32_t dy = point.y - icon->_press_start_y;
            if (dx > 10 || dx < -10 || dy > 10 || dy < -10) {
                icon->_flags.is_dragged = true;
            }
        }
        break;
    }
    case LV_EVENT_PRESS_LOST:
        ESP_UTILS_LOGD("Press lost");
        icon->_flags.is_pressed_losted = true;
        [[fallthrough]];
    case LV_EVENT_RELEASED:
        ESP_UTILS_LOGD("Released");
        // Zoom in icon
        lv_image_set_scale(icon_image_obj, icon->_image_default_zoom);
        lv_obj_set_size(icon_image_obj, icon->_data.image.default_size.width, icon->_data.image.default_size.height);
        lv_obj_refr_size(icon_image_obj);
        break;
    default:
        ESP_UTILS_CHECK_FALSE_EXIT(false, "Invalid event code(%d)", event_code);
        break;
    }
}

} // namespace esp_brookesia::systems::phone
