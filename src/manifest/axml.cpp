// Binary XML writer + reader (Android AXML format, self-written).
#include "manifest/axml.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "manifest/diag_util.h"
#include "packaging/arsc_writer.h"

namespace tiedirect {

const AxmlAttribute* AxmlElement::find_attr(const std::string& name) const {
  for (const auto& a : attrs)
    if (a.name == name) return &a;
  return nullptr;
}

const AxmlAttribute* AxmlElement::find_attr(const std::string& ns,
                                           const std::string& name) const {
  for (const auto& a : attrs)
    if (a.ns_uri == ns && a.name == name) return &a;
  return nullptr;
}

std::string AxmlElement::attr_value(const std::string& ns,
                                    const std::string& name,
                                    const std::string& fallback) const {
  const AxmlAttribute* a = find_attr(ns, name);
  return a == nullptr ? fallback : a->value;
}

bool utf8_to_utf16(const std::string& utf8, std::vector<uint16_t>* out) {
  out->clear();
  size_t i = 0;
  while (i < utf8.size()) {
    uint8_t b = static_cast<uint8_t>(utf8[i]);
    uint32_t cp = 0;
    int n = 0;
    if (b < 0x80) {
      cp = b;
      n = 1;
    } else if ((b & 0xE0) == 0xC0) {
      cp = b & 0x1F;
      n = 2;
    } else if ((b & 0xF0) == 0xE0) {
      cp = b & 0x0F;
      n = 3;
    } else if ((b & 0xF8) == 0xF0) {
      cp = b & 0x07;
      n = 4;
    } else {
      return false;
    }
    if (i + n > utf8.size()) return false;
    for (int k = 1; k < n; ++k) {
      uint8_t c = static_cast<uint8_t>(utf8[i + k]);
      if ((c & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (c & 0x3F);
    }
    i += n;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out->push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      out->push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out->push_back(static_cast<uint16_t>(cp));
    }
  }
  return true;
}

std::string utf16_to_utf8(const uint16_t* units, size_t count) {
  std::string out;
  auto push = [&](uint32_t cp) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  };
  for (size_t i = 0; i < count; ++i) {
    uint16_t u = units[i];
    if (u >= 0xD800 && u <= 0xDBFF && i + 1 < count) {
      uint16_t lo = units[i + 1];
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        push(0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
        ++i;
        continue;
      }
    }
    push(u);
  }
  return out;
}

namespace {
void Put16(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void Put32(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void Put32At(std::vector<uint8_t>* out, size_t pos, uint32_t v) {
  (*out)[pos] = static_cast<uint8_t>(v & 0xFF);
  (*out)[pos + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  (*out)[pos + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
  (*out)[pos + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
void Pad4(std::vector<uint8_t>* out) {
  while (out->size() % 4 != 0) out->push_back(0);
}
uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

// Compare two strings by UTF-16 code unit order (design §6.3).
bool Utf16Less(const std::string& a, const std::string& b) {
  std::vector<uint16_t> au, bu;
  utf8_to_utf16(a, &au);
  utf8_to_utf16(b, &bu);
  size_t n = std::min(au.size(), bu.size());
  for (size_t i = 0; i < n; ++i) {
    if (au[i] != bu[i]) return au[i] < bu[i];
  }
  return au.size() < bu.size();
}

void CollectStrings(const AxmlElement& el, std::vector<std::string>* all) {
  all->push_back(el.name);
  for (const auto& a : el.attrs) {
    if (!a.ns_uri.empty()) all->push_back(a.ns_uri);
    all->push_back(a.name);
    if (a.kind == AxmlAttribute::Kind::String) all->push_back(a.value);
  }
  for (const auto& child : el.children) CollectStrings(child, all);
}

uint32_t Idx(const std::unordered_map<std::string, uint32_t>& index,
             const std::string& s) {
  auto it = index.find(s);
  return it == index.end() ? 0xFFFFFFFFu : it->second;
}

// Framework resource IDs for android: attribute names, used for the
// resource map (type 0x0180). Verified against AOSP
// core/res/res/values/public.xml and the resource maps of real
// aapt-built APKs (Tiecode host APK, 41 entries; Gallery v2.7.4).
// Only verified entries are listed; unknown names map to 0, which
// PackageParser treats as "not this attribute" (same as before).
uint32_t AndroidAttrResId(const std::string& name) {
  static const std::pair<const char*, uint32_t> kTable[] = {
      {"theme", 0x01010000},
      {"label", 0x01010001},
      {"icon", 0x01010002},
      {"name", 0x01010003},
      {"manageSpaceActivity", 0x01010004},
      {"permission", 0x01010006},
      {"protectionLevel", 0x01010009},
      {"permissionGroup", 0x0101000a},
      {"sharedUserId", 0x0101000b},
      {"hasCode", 0x0101000c},
      {"persistent", 0x0101000d},
      {"enabled", 0x0101000e},
      {"debuggable", 0x0101000f},
      {"exported", 0x01010010},
      {"process", 0x01010011},
      {"taskAffinity", 0x01010012},
      {"multiprocess", 0x01010013},
      {"authorities", 0x01010018},
      {"grantUriPermissions", 0x0101001b},
      {"launchMode", 0x0101001d},
      {"screenOrientation", 0x0101001e},
      {"configChanges", 0x0101001f},
      {"description", 0x01010020},
      {"value", 0x01010024},
      {"resource", 0x01010025},
      {"mimeType", 0x01010026},
      {"scheme", 0x01010027},
      {"host", 0x01010028},
      {"pathPattern", 0x0101002c},
      {"glEsVersion", 0x01010281},
      {"targetActivity", 0x01010202},
      {"minSdkVersion", 0x0101020c},
      {"versionCode", 0x0101021b},
      {"versionName", 0x0101021c},
      {"windowSoftInputMode", 0x0101022b},
      {"targetSdkVersion", 0x01010270},
      {"allowBackup", 0x01010280},
      {"largeHeap", 0x0101035a},
      {"supportsRtl", 0x010103af},
      {"extractNativeLibs", 0x010104ea},
      {"usesCleartextTraffic", 0x010104ec},
      {"resizeableActivity", 0x010104f6},
      {"directBootAware", 0x01010505},
      {"compileSdkVersion", 0x01010572},
      {"compileSdkVersionCodename", 0x01010573},
      {"appComponentFactory", 0x0101057a},
      {"requestLegacyExternalStorage", 0x01010603},
  };
  for (const auto& kv : kTable)
    if (name == kv.first) return kv.second;
  return 0;
}
}  // namespace

// D-INT-88: framework style resource ids (android.R.style). Verified
// against API 35 android.jar (javap -constants android.R$style);
// Theme.NoTitleBar.Fullscreen cross-checked against aapt2 output
// (0x01030007). Only app-theme-plausible styles are listed (no dialog /
// panel / input-method variants); unknown names/ids are not in the table
// and callers fall back to the string form (previous behaviour).
const std::pair<const char*, int32_t> kFrameworkStyles[] = {
    {"Theme", 0x01030005},
    {"Theme.NoTitleBar", 0x01030006},
    {"Theme.NoTitleBar.Fullscreen", 0x01030007},
    {"Theme.Black", 0x01030008},
    {"Theme.Black.NoTitleBar", 0x01030009},
    {"Theme.Black.NoTitleBar.Fullscreen", 0x0103000a},
    {"Theme.Light", 0x0103000c},
    {"Theme.Light.NoTitleBar", 0x0103000d},
    {"Theme.Light.NoTitleBar.Fullscreen", 0x0103000e},
    {"Theme.Holo", 0x0103006b},
    {"Theme.Holo.NoActionBar", 0x0103006c},
    {"Theme.Holo.NoActionBar.Fullscreen", 0x0103006d},
    {"Theme.Holo.Light", 0x0103006e},
    {"Theme.Holo.Light.NoActionBar", 0x010300f0},
    {"Theme.Holo.Light.NoActionBar.Fullscreen", 0x010300f1},
    {"Theme.DeviceDefault", 0x01030128},
    {"Theme.DeviceDefault.NoActionBar", 0x01030129},
    {"Theme.DeviceDefault.NoActionBar.Fullscreen", 0x0103012a},
    {"Theme.DeviceDefault.Light", 0x0103012b},
    {"Theme.DeviceDefault.Light.NoActionBar", 0x0103012c},
    {"Theme.DeviceDefault.Light.NoActionBar.Fullscreen", 0x0103012d},
    {"Theme.Material", 0x01030224},
    {"Theme.Material.NoActionBar", 0x0103022e},
    {"Theme.Material.NoActionBar.Fullscreen", 0x0103022f},
    {"Theme.Material.Light", 0x01030237},
    {"Theme.Material.Light.NoActionBar", 0x01030241},
    {"Theme.Material.Light.NoActionBar.Fullscreen", 0x01030242},
};

bool FrameworkStyleId(const std::string& style_name, int32_t* out_id) {
  for (const auto& kv : kFrameworkStyles) {
    if (style_name == kv.first) {
      *out_id = kv.second;
      return true;
    }
  }
  return false;
}

bool FrameworkStyleName(int32_t res_id, std::string* out_canonical) {
  for (const auto& kv : kFrameworkStyles) {
    if (res_id == kv.second) {
      *out_canonical = std::string("@android:style/") + kv.first;
      return true;
    }
  }
  return false;
}


// D-INT-121: framework mipmap ids (android.R.mipmap, API 35 android.jar)——
// 全表只有 1 项（sym_def_app_icon = 0x010D0000，设计 §1.7 已核）。
static const std::pair<const char*, int32_t> kFrameworkMipmaps[] = {
    {"sym_def_app_icon", 0x010D0000},
};

// D-INT-121: framework drawable ids (android.R.drawable, API 35
// android.jar, 174 项；由 /tmp/r_consts.py 自 android.jar 读出，
// 非手抄；sym_def_app_icon = 0x01080093 与设计 §1.7 一致。
static const std::pair<const char*, int32_t> kFrameworkDrawables[] = {
    {"alert_dark_frame", 0x01080000},
    {"alert_light_frame", 0x01080001},
    {"arrow_down_float", 0x01080002},
    {"arrow_up_float", 0x01080003},
    {"btn_default", 0x01080004},
    {"btn_default_small", 0x01080005},
    {"btn_dropdown", 0x01080006},
    {"btn_minus", 0x01080007},
    {"btn_plus", 0x01080008},
    {"btn_radio", 0x01080009},
    {"btn_star", 0x0108000a},
    {"btn_star_big_off", 0x0108000b},
    {"btn_star_big_on", 0x0108000c},
    {"button_onoff_indicator_on", 0x0108000d},
    {"button_onoff_indicator_off", 0x0108000e},
    {"checkbox_off_background", 0x0108000f},
    {"checkbox_on_background", 0x01080010},
    {"dialog_frame", 0x01080011},
    {"divider_horizontal_bright", 0x01080012},
    {"divider_horizontal_textfield", 0x01080013},
    {"divider_horizontal_dark", 0x01080014},
    {"divider_horizontal_dim_dark", 0x01080015},
    {"edit_text", 0x01080016},
    {"btn_dialog", 0x01080017},
    {"editbox_background", 0x01080018},
    {"editbox_background_normal", 0x01080019},
    {"editbox_dropdown_dark_frame", 0x0108001a},
    {"editbox_dropdown_light_frame", 0x0108001b},
    {"gallery_thumb", 0x0108001c},
    {"ic_delete", 0x0108001d},
    {"ic_lock_idle_charging", 0x0108001e},
    {"ic_lock_idle_lock", 0x0108001f},
    {"ic_lock_idle_low_battery", 0x01080020},
    {"ic_media_ff", 0x01080021},
    {"ic_media_next", 0x01080022},
    {"ic_media_pause", 0x01080023},
    {"ic_media_play", 0x01080024},
    {"ic_media_previous", 0x01080025},
    {"ic_media_rew", 0x01080026},
    {"ic_dialog_alert", 0x01080027},
    {"ic_dialog_dialer", 0x01080028},
    {"ic_dialog_email", 0x01080029},
    {"ic_dialog_map", 0x0108002a},
    {"ic_input_add", 0x0108002b},
    {"ic_input_delete", 0x0108002c},
    {"ic_input_get", 0x0108002d},
    {"ic_lock_idle_alarm", 0x0108002e},
    {"ic_lock_lock", 0x0108002f},
    {"ic_lock_power_off", 0x01080030},
    {"ic_lock_silent_mode", 0x01080031},
    {"ic_lock_silent_mode_off", 0x01080032},
    {"ic_menu_add", 0x01080033},
    {"ic_menu_agenda", 0x01080034},
    {"ic_menu_always_landscape_portrait", 0x01080035},
    {"ic_menu_call", 0x01080036},
    {"ic_menu_camera", 0x01080037},
    {"ic_menu_close_clear_cancel", 0x01080038},
    {"ic_menu_compass", 0x01080039},
    {"ic_menu_crop", 0x0108003a},
    {"ic_menu_day", 0x0108003b},
    {"ic_menu_delete", 0x0108003c},
    {"ic_menu_directions", 0x0108003d},
    {"ic_menu_edit", 0x0108003e},
    {"ic_menu_gallery", 0x0108003f},
    {"ic_menu_help", 0x01080040},
    {"ic_menu_info_details", 0x01080041},
    {"ic_menu_manage", 0x01080042},
    {"ic_menu_mapmode", 0x01080043},
    {"ic_menu_month", 0x01080044},
    {"ic_menu_more", 0x01080045},
    {"ic_menu_my_calendar", 0x01080046},
    {"ic_menu_mylocation", 0x01080047},
    {"ic_menu_myplaces", 0x01080048},
    {"ic_menu_preferences", 0x01080049},
    {"ic_menu_recent_history", 0x0108004a},
    {"ic_menu_report_image", 0x0108004b},
    {"ic_menu_revert", 0x0108004c},
    {"ic_menu_rotate", 0x0108004d},
    {"ic_menu_save", 0x0108004e},
    {"ic_menu_search", 0x0108004f},
    {"ic_menu_send", 0x01080050},
    {"ic_menu_set_as", 0x01080051},
    {"ic_menu_share", 0x01080052},
    {"ic_menu_slideshow", 0x01080053},
    {"ic_menu_today", 0x01080054},
    {"ic_menu_upload", 0x01080055},
    {"ic_menu_upload_you_tube", 0x01080056},
    {"ic_menu_view", 0x01080057},
    {"ic_menu_week", 0x01080058},
    {"ic_menu_zoom", 0x01080059},
    {"ic_notification_clear_all", 0x0108005a},
    {"ic_notification_overlay", 0x0108005b},
    {"ic_partial_secure", 0x0108005c},
    {"ic_popup_disk_full", 0x0108005d},
    {"ic_popup_reminder", 0x0108005e},
    {"ic_popup_sync", 0x0108005f},
    {"ic_search_category_default", 0x01080060},
    {"ic_secure", 0x01080061},
    {"list_selector_background", 0x01080062},
    {"menu_frame", 0x01080063},
    {"menu_full_frame", 0x01080064},
    {"menuitem_background", 0x01080065},
    {"picture_frame", 0x01080066},
    {"presence_away", 0x01080067},
    {"presence_busy", 0x01080068},
    {"presence_invisible", 0x01080069},
    {"presence_offline", 0x0108006a},
    {"presence_online", 0x0108006b},
    {"progress_horizontal", 0x0108006c},
    {"progress_indeterminate_horizontal", 0x0108006d},
    {"radiobutton_off_background", 0x0108006e},
    {"radiobutton_on_background", 0x0108006f},
    {"spinner_background", 0x01080070},
    {"spinner_dropdown_background", 0x01080071},
    {"star_big_on", 0x01080072},
    {"star_big_off", 0x01080073},
    {"star_on", 0x01080074},
    {"star_off", 0x01080075},
    {"stat_notify_call_mute", 0x01080076},
    {"stat_notify_chat", 0x01080077},
    {"stat_notify_error", 0x01080078},
    {"stat_notify_more", 0x01080079},
    {"stat_notify_sdcard", 0x0108007a},
    {"stat_notify_sdcard_usb", 0x0108007b},
    {"stat_notify_sync", 0x0108007c},
    {"stat_notify_sync_noanim", 0x0108007d},
    {"stat_notify_voicemail", 0x0108007e},
    {"stat_notify_missed_call", 0x0108007f},
    {"stat_sys_data_bluetooth", 0x01080080},
    {"stat_sys_download", 0x01080081},
    {"stat_sys_download_done", 0x01080082},
    {"stat_sys_headset", 0x01080083},
    {"stat_sys_phone_call", 0x01080084},
    {"stat_sys_phone_call_forward", 0x01080085},
    {"stat_sys_phone_call_on_hold", 0x01080086},
    {"stat_sys_speakerphone", 0x01080087},
    {"stat_sys_upload", 0x01080088},
    {"stat_sys_upload_done", 0x01080089},
    {"stat_sys_warning", 0x0108008a},
    {"status_bar_item_app_background", 0x0108008b},
    {"status_bar_item_background", 0x0108008c},
    {"sym_action_call", 0x0108008d},
    {"sym_action_chat", 0x0108008e},
    {"sym_action_email", 0x0108008f},
    {"sym_call_incoming", 0x01080090},
    {"sym_call_missed", 0x01080091},
    {"sym_call_outgoing", 0x01080092},
    {"sym_def_app_icon", 0x01080093},
    {"sym_contact_card", 0x01080094},
    {"title_bar", 0x01080095},
    {"toast_frame", 0x01080096},
    {"zoom_plate", 0x01080097},
    {"screen_background_dark", 0x01080098},
    {"screen_background_light", 0x01080099},
    {"bottom_bar", 0x0108009a},
    {"ic_dialog_info", 0x0108009b},
    {"ic_menu_sort_alphabetically", 0x0108009c},
    {"ic_menu_sort_by_size", 0x0108009d},
    {"ic_btn_speak_now", 0x010800a4},
    {"dark_header", 0x010800a5},
    {"title_bar_tall", 0x010800a6},
    {"stat_sys_vp_phone_call", 0x010800a7},
    {"stat_sys_vp_phone_call_on_hold", 0x010800a8},
    {"screen_background_dark_transparent", 0x010800a9},
    {"screen_background_light_transparent", 0x010800aa},
    {"stat_notify_sdcard_prepare", 0x010800ab},
    {"presence_video_away", 0x010800ac},
    {"presence_video_busy", 0x010800ad},
    {"presence_video_online", 0x010800ae},
    {"presence_audio_away", 0x010800af},
    {"presence_audio_busy", 0x010800b0},
    {"presence_audio_online", 0x010800b1},
    {"dialog_holo_dark_frame", 0x010800b2},
    {"dialog_holo_light_frame", 0x010800b3},
};

bool FrameworkMipmapId(const std::string& name, int32_t* out_id) {
  for (const auto& kv : kFrameworkMipmaps) {
    if (name == kv.first) {
      *out_id = kv.second;
      return true;
    }
  }
  return false;
}

bool FrameworkMipmapName(int32_t res_id, std::string* out_canonical) {
  for (const auto& kv : kFrameworkMipmaps) {
    if (res_id == kv.second) {
      *out_canonical = std::string("@android:mipmap/") + kv.first;
      return true;
    }
  }
  return false;
}

bool FrameworkDrawableId(const std::string& name, int32_t* out_id) {
  for (const auto& kv : kFrameworkDrawables) {
    if (name == kv.first) {
      *out_id = kv.second;
      return true;
    }
  }
  return false;
}

bool FrameworkDrawableName(int32_t res_id, std::string* out_canonical) {
  for (const auto& kv : kFrameworkDrawables) {
    if (res_id == kv.second) {
      *out_canonical = std::string("@android:drawable/") + kv.first;
      return true;
    }
  }
  return false;
}

bool write_axml(const AxmlElement& root, std::vector<uint8_t>* out,
                Diagnostics& diags) {
  if (root.name.empty()) {
    manifest_detail::ReportError(diags, "MFT-312", "AXML 根元素名为空");
    return false;
  }
  std::vector<std::string> all;
  all.push_back(kAndroidNamespace);
  all.push_back("android");
  CollectStrings(root, &all);
  std::sort(all.begin(), all.end(), Utf16Less);
  all.erase(std::unique(all.begin(), all.end()), all.end());
  // D-INT-122 第 3 项：串池属性名在前（与 aapt2/Aster 同构）。
  // 资源映射（0x0180）只覆盖池的前 K 条，Android 的
  // ResXMLTree::getResourceID 按池下标查映射，超出映射长度即 0；
  // 若属性名散落在池中，短映射就够不到它们。故把有框架资源 ID 的
  // 串（即属性名，AndroidAttrResId != 0）稳定分区到池首，其余串
  // 仍按 Utf16Less 排在后面；两组内部顺序不变（stable_partition）。
  size_t attr_count = static_cast<size_t>(
      std::stable_partition(all.begin(), all.end(),
                            [](const std::string& s) {
                              return AndroidAttrResId(s) != 0;
                            }) -
      all.begin());
  std::unordered_map<std::string, uint32_t> index;
  for (uint32_t i = 0; i < all.size(); ++i) index[all[i]] = i;

  std::vector<uint8_t> buf;
  // File header (type 0x0003, headerSize 8); size patched at the end.
  Put16(&buf, 0x0003);
  Put16(&buf, 8);
  Put32(&buf, 0);
  // String pool (type 0x0001).
  size_t pool_start = buf.size();
  Put16(&buf, 0x0001);
  Put16(&buf, 28);
  Put32(&buf, 0);  // size, patched below
  Put32(&buf, static_cast<uint32_t>(all.size()));
  Put32(&buf, 0);  // styleCount
  // 图标修法后续：清单串池改 UTF-8 编码（flags 0x100，aapt2 同款）。
  // 旧 UTF-16 池写出的 label/icon 真机不认（干净重装仍显示机器人 +
  // 包名），主机侧 aapt2/verify-apk 均通过，唯一与 aapt2 的差异就是
  // 串池编码。串编码复用 arsc_writer 的 EncodeUtf8String（[UTF-16
  // 长度][UTF-8 长度] + 字节 + NUL）；排序仍按 UTF-16 码元序
  //（Utf16Less），不动。
  Put32(&buf, 0x100);  // flags: UTF-8
  Put32(&buf, 28 + 4 * static_cast<uint32_t>(all.size()));  // stringsStart
  Put32(&buf, 0);                                          // stylesStart
  std::vector<size_t> offset_slots;
  for (size_t i = 0; i < all.size(); ++i) {
    offset_slots.push_back(buf.size());
    Put32(&buf, 0);
  }
  for (size_t i = 0; i < all.size(); ++i) {
    size_t string_start = buf.size() - (pool_start + 28 +
                                        4 * static_cast<uint32_t>(all.size()));
    Put32At(&buf, offset_slots[i], static_cast<uint32_t>(string_start));
    // 先严格校验 UTF-8（非法字节报 MFT-312，与旧行为一致；
    // EncodeUtf8String 内部是宽容转换，非法字节会变 U+FFFD）。
    std::vector<uint16_t> units;
    if (!utf8_to_utf16(all[i], &units)) {
      manifest_detail::ReportError(diags, "MFT-312",
                                   "AXML 字符串含非法 UTF-8: " + all[i]);
      return false;
    }
    std::vector<uint8_t> encoded = EncodeUtf8String(all[i]);
    buf.insert(buf.end(), encoded.begin(), encoded.end());
  }
  Pad4(&buf);
  Put32At(&buf, pool_start + 4,
          static_cast<uint32_t>(buf.size() - pool_start));
  // Resource map (type 0x0180): one u32 per attribute-name pool
  // entry, indexed by pool index (D-INT-21; D-INT-122 第 3 项改短
  // 映射，与 aapt2/Aster 同构）。串池已把属性名排在前面（共
  // attr_count 条），映射只覆盖它们；Android 的
  // ResXMLTree::getResourceID 按池下标查映射，超出映射长度即 0
  // （非属性串本来就是 0），故短映射与全长映射等价，只是少写
  // (all.size() - attr_count) 个 0。PackageParser resolves every
  // android: attribute by its framework resource ID through this map;
  // with an empty map every attribute resolves to 0, so <activity>
  // "does not specify android:name" and dump tools show elements
  // with no attribute values at all.
  Put16(&buf, 0x0180);
  Put16(&buf, 8);
  Put32(&buf, 8 + 4 * static_cast<uint32_t>(attr_count));
  for (size_t i = 0; i < attr_count; ++i)
    Put32(&buf, AndroidAttrResId(all[i]));
  // Start namespace: prefix "android" -> android URI.
  auto chunk_ns = [&](uint16_t type) {
    Put16(&buf, type);
    Put16(&buf, 16);
    Put32(&buf, 24);
    Put32(&buf, 1);           // lineNumber
    Put32(&buf, 0xFFFFFFFFu);  // comment
    Put32(&buf, Idx(index, "android"));
    Put32(&buf, Idx(index, kAndroidNamespace));
  };
  chunk_ns(0x0100);
  // Element tree.
  std::function<void(const AxmlElement&)> write_el =
      [&](const AxmlElement& el) {
        size_t start = buf.size();
        Put16(&buf, 0x0102);
        // D-INT-20 (ground truth: real aapt APKs, e.g. Gallery
        // v2.7.4 and the Tiecode host APK): START_ELEM headerSize is
        // 16 (ResXMLTree_node only) and attributeStart is 20, i.e.
        // relative to the end of the 16-byte node header, not to the
        // chunk start. apksig slices chunk contents at
        // chunk_start + headerSize and treats attributeStart as an
        // offset into those contents; writing 36/36 made it read
        // the attribute metadata out of the first attribute's bytes
        // ("Attributes end/start offset out of bounds").
        Put16(&buf, 16);
        Put32(&buf, 0);  // size, patched below
        Put32(&buf, 1);  // lineNumber
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, 0xFFFFFFFFu);  // ns
        Put32(&buf, Idx(index, el.name));
        Put16(&buf, 20);  // attributeStart: 20, relative to the end
                           // of the 16-byte node header (aapt writes
                           // 20, not 36; see D-INT-20 above).
        Put16(&buf, 20);  // attributeSize
        Put16(&buf, static_cast<uint16_t>(el.attrs.size()));
        Put16(&buf, 0);  // idIndex
        Put16(&buf, 0);  // classIndex
        Put16(&buf, 0);  // styleIndex
        // D-INT-122 第 4 轮（图标修法，2026-12-10）：元素内属性按
        // 资源 id 升序写出。设备解析器按资源 id 查属性（疑似二分
        // 查找），属性未按 id 升序时 label/icon（有时还有
        // versionCode/versionName）查不到、回退包名与默认图标；
        // aapt2 一律按 id 升序写属性。修法：android-ns 属性按框架
        // 资源 id 升序在前，再跟无 ns / 未知 id 属性（相对顺序不
        // 变，stable_sort）。根因证据：S1（我方清单只改属性顺序、
        // 仍 1800 字节、同属性多重集）真机通过，我方清单失败；
        // AndroidAttrResId 表已按 API 35 android.jar R.attr 核对。
        std::vector<size_t> attr_order(el.attrs.size());
        for (size_t i = 0; i < attr_order.size(); ++i) attr_order[i] = i;
        auto attr_rank = [](const AxmlAttribute& a) {
          if (a.ns_uri == kAndroidNamespace &&
              AndroidAttrResId(a.name) != 0)
            return 0;
          return 1;
        };
        std::stable_sort(attr_order.begin(), attr_order.end(),
                         [&](size_t i, size_t j) {
                           const AxmlAttribute& a = el.attrs[i];
                           const AxmlAttribute& b = el.attrs[j];
                           int ra = attr_rank(a), rb = attr_rank(b);
                           if (ra != rb) return ra < rb;
                           if (ra == 0)
                             return AndroidAttrResId(a.name) <
                                    AndroidAttrResId(b.name);
                           return false;
                         });
        for (size_t ai : attr_order) {
          const AxmlAttribute& a = el.attrs[ai];
          Put32(&buf, a.ns_uri.empty() ? 0xFFFFFFFFu : Idx(index, a.ns_uri));
          Put32(&buf, Idx(index, a.name));
          Put32(&buf, a.kind == AxmlAttribute::Kind::String
                          ? Idx(index, a.value)
                          : 0xFFFFFFFFu);
          Put16(&buf, 8);  // value size
          buf.push_back(0);  // res0
          uint8_t dtype = 0x03;
          uint32_t data = 0;
          if (a.kind == AxmlAttribute::Kind::String) {
            dtype = 0x03;
            data = Idx(index, a.value);
          } else if (a.kind == AxmlAttribute::Kind::Reference) {
            // D-INT-88: TYPE_REFERENCE (0x01); raw value is absent
            // (0xFFFFFFFF), like aapt2. The value string is NOT in
            // the pool (only Kind::String values are pooled above).
            dtype = 0x01;
            data = static_cast<uint32_t>(a.ref_value);
          } else if (a.kind == AxmlAttribute::Kind::IntDec) {
            dtype = 0x10;
            data = static_cast<uint32_t>(a.int_value);
          } else {
            dtype = 0x12;
            data = static_cast<uint32_t>(a.int_value);
          }
          buf.push_back(dtype);
          Put32(&buf, data);
        }
        Put32At(&buf, start + 4,
                static_cast<uint32_t>(buf.size() - start));
        for (const auto& child : el.children) write_el(child);
        Put16(&buf, 0x0103);
        Put16(&buf, 16);
        Put32(&buf, 24);
        Put32(&buf, 1);
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, Idx(index, el.name));
      };
  write_el(root);
  chunk_ns(0x0101);
  Put32At(&buf, 4, static_cast<uint32_t>(buf.size()));
  *out = std::move(buf);
  return true;
}

namespace {
struct Pool {
  std::vector<std::string> strings;
  std::string get(uint32_t idx) const {
    if (idx == 0xFFFFFFFFu || idx >= strings.size()) return "";
    return strings[idx];
  }
};
}  // namespace

bool read_axml(const std::vector<uint8_t>& bytes, AxmlElement* root,
               Diagnostics& diags) {
  auto fail = [&](const std::string& msg) {
    manifest_detail::ReportError(diags, "MFT-312", "AXML 解析失败: " + msg);
    return false;
  };
  if (bytes.size() < 8 || Rd16(bytes.data()) != 0x0003)
    return fail("不是 AXML 文件（魔数不符）");
  uint32_t file_size = Rd32(bytes.data() + 4);
  if (file_size != bytes.size())
    return fail("AXML 头部 size 与实际长度不符");
  Pool pool;
  std::vector<AxmlElement> stack;
  AxmlElement doc;
  bool have_root = false;
  size_t pos = 8;
  while (pos + 8 <= bytes.size()) {
    uint16_t type = Rd16(bytes.data() + pos);
    uint16_t header_size = Rd16(bytes.data() + pos + 2);
    uint32_t size = Rd32(bytes.data() + pos + 4);
    if (size < 8 || pos + size > bytes.size() || header_size < 8)
      return fail("块头部非法");
    const uint8_t* chunk = bytes.data() + pos;
    if (type == 0x0001) {
      // String pool.
      if (size < 28) return fail("字符串池过小");
      uint32_t count = Rd32(chunk + 8);
      uint32_t flags = Rd32(chunk + 16);
      uint32_t strings_start = Rd32(chunk + 20);
      bool utf8 = (flags & 0x100) != 0;
      pool.strings.clear();
      for (uint32_t i = 0; i < count; ++i) {
        if (28 + 4 * (i + 1) > size) return fail("字符串池偏移表越界");
        uint32_t off = Rd32(chunk + 28 + 4 * i);
        size_t sp = strings_start + off;
        if (sp + 2 > size) return fail("字符串偏移越界");
        if (utf8) {
          // UTF-8 串（aapt2 同款）：[UTF-16 长度][UTF-8 长度] + 字节 +
          // NUL；每个长度 <0x80 时 1 字节，否则 2 字节（首字节高位置位）。
          // 第一长度（UTF-16 长度）只消费、不交叉核对——读器只保证
          // 不越界、不崩溃，与 UTF-16 分支的宽容口径一致。
          size_t p = sp;
          uint32_t u8len = 0;
          for (int which = 0; which < 2; ++which) {
            if (p + 1 > size) return fail("字符串长度越界");
            uint8_t b0 = chunk[p];
            uint32_t len = 0;
            if (b0 & 0x80) {
              if (p + 2 > size) return fail("字符串长度越界");
              len = ((static_cast<uint32_t>(b0 & 0x7F) << 8) |
                     chunk[p + 1]);
              p += 2;
            } else {
              len = b0;
              p += 1;
            }
            if (which == 1) u8len = len;
          }
          if (p + u8len + 1 > size) return fail("字符串数据越界");
          pool.strings.push_back(std::string(
              reinterpret_cast<const char*>(chunk + p), u8len));
          continue;
        }
        uint32_t len = Rd16(chunk + sp);
        size_t p = sp + 2;
        if (len & 0x8000) {
          if (p + 2 > size) return fail("字符串长度越界");
          len = ((len & 0x7FFF) << 16) | Rd16(chunk + p);
          p += 2;
        }
        if (p + 2 * len + 2 > size) return fail("字符串数据越界");
        std::vector<uint16_t> units(len);
        for (uint32_t k = 0; k < len; ++k)
          units[k] = Rd16(chunk + p + 2 * k);
        pool.strings.push_back(utf16_to_utf8(units.data(), units.size()));
      }
    } else if (type == 0x0100 || type == 0x0101) {
      // Namespace start/end: nothing to record for the tree.
    } else if (type == 0x0102) {
      if (size < 36) return fail("起始元素块过小");
      uint32_t ns_idx = Rd32(chunk + 16);
      uint32_t name_idx = Rd32(chunk + 20);
      uint16_t attr_start = Rd16(chunk + 24);
      uint16_t attr_size = Rd16(chunk + 26);
      uint16_t attr_count = Rd16(chunk + 28);
      (void)ns_idx;
      if (attr_size != 0 && attr_size != 20) return fail("属性大小非法");
      AxmlElement el;
      el.name = pool.get(name_idx);
      if (el.name.empty()) return fail("元素名解析失败");
      for (uint16_t i = 0; i < attr_count; ++i) {
        // D-INT-20: attributeStart is relative to the end of the
        // 16-byte node header, so attributes live at chunk + 16 +
        // attr_start (aapt writes 20 -> chunk + 36).
        size_t ap = 16 + attr_start + static_cast<size_t>(i) * 20;
        if (ap + 20 > size) return fail("属性越界");
        const uint8_t* a = chunk + ap;
        uint32_t a_ns = Rd32(a);
        uint32_t a_name = Rd32(a + 4);
        uint16_t v_size = Rd16(a + 12);
        uint8_t v_type = a[15];
        uint32_t v_data = Rd32(a + 16);
        if (v_size != 8) return fail("属性值大小非法");
        AxmlAttribute attr;
        attr.ns_uri = pool.get(a_ns);
        attr.name = pool.get(a_name);
        if (v_type == 0x03) {
          attr.kind = AxmlAttribute::Kind::String;
          attr.value = pool.get(v_data);
        } else if (v_type == 0x01) {
          // D-INT-88: TYPE_REFERENCE. Keep the id; recover the
          // canonical "@android:style/<Name>" when it is a known
          // framework style, "@android:mipmap/<Name>" /
          // "@android:drawable/<Name>" when it is a known framework
          // icon (D-INT-121), else render "@0x........" (aapt2 form;
          // app ids cannot be named back — the name is not in the
          // pool and there is no resource table here).
          attr.kind = AxmlAttribute::Kind::Reference;
          attr.ref_value = static_cast<int32_t>(v_data);
          std::string nm;
          if (FrameworkStyleName(attr.ref_value, &nm) ||
              FrameworkMipmapName(attr.ref_value, &nm) ||
              FrameworkDrawableName(attr.ref_value, &nm)) {
            attr.value = nm;
          } else {
            char tmp[16];
            snprintf(tmp, sizeof(tmp), "@0x%08x", v_data);
            attr.value = tmp;
          }
        } else if (v_type == 0x10) {
          attr.kind = AxmlAttribute::Kind::IntDec;
          attr.int_value = static_cast<int32_t>(v_data);
          attr.value = std::to_string(attr.int_value);
        } else if (v_type == 0x12) {
          attr.kind = AxmlAttribute::Kind::Bool;
          attr.int_value = v_data ? 1 : 0;
          attr.value = v_data ? "true" : "false";
        } else if (v_type == 0x11) {
          attr.kind = AxmlAttribute::Kind::IntDec;
          attr.int_value = static_cast<int32_t>(v_data);
          char tmp[16];
          snprintf(tmp, sizeof(tmp), "0x%x", v_data);
          attr.value = tmp;
        } else {
          // Other typed values: keep the raw hex rendering.
          attr.kind = AxmlAttribute::Kind::String;
          char tmp[16];
          snprintf(tmp, sizeof(tmp), "0x%x", v_data);
          attr.value = tmp;
        }
        el.attrs.push_back(std::move(attr));
      }
      stack.push_back(std::move(el));
    } else if (type == 0x0103) {
      if (stack.empty()) return fail("结束元素无匹配起始");
      AxmlElement done = std::move(stack.back());
      stack.pop_back();
      if (stack.empty()) {
        if (have_root) return fail("多个根元素");
        doc = std::move(done);
        have_root = true;
      } else {
        stack.back().children.push_back(std::move(done));
      }
    } else if (type == 0x0180 || type == 0x0104) {
      // Resource map / CDATA: skipped.
    } else {
      return fail("未知块类型 0x" + std::to_string(type));
    }
    pos += size;
  }
  if (!stack.empty()) return fail("元素未闭合");
  if (!have_root) return fail("无根元素");
  *root = std::move(doc);
  return true;
}

}  // namespace tiedirect
