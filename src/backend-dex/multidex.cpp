// multidex 分包（第 3 阶段 W7，设计 §5）。算法见 multidex.h 文件头。
#include "backend-dex/multidex.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace tiedirect {
namespace {

// 描述符里出现的 `L...;` 类型（去重计数用：每出现一次计 1）。
void add_descriptor_refs(const std::string& desc,
                         std::unordered_map<std::string, int>& edges) {
  size_t i = 0;
  while (i < desc.size()) {
    if (desc[i] != 'L') {
      ++i;
      continue;
    }
    size_t semi = desc.find(';', i);
    if (semi == std::string::npos) break;
    edges[desc.substr(i + 1, semi - i - 1)] += 1;
    i = semi + 1;
  }
}

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// 类末段名（binary_name 最后一个 '/' 之后）。
std::string simple_name(const std::string& binary_name) {
  size_t p = binary_name.rfind('/');
  return p == std::string::npos ? binary_name : binary_name.substr(p + 1);
}

// 回调载体类（设计 §5.3 步骤 2）：模板类（末段以 TieDirect 开头）
// 或 JS 接口类。合成类（$Code 持有类、$N 内部类）不在此列，只按
// 启动期可达性进主 dex。
bool is_carrier_class(const CarrierClass& cls) {
  if (cls.is_js_interface_class) return true;
  return simple_name(cls.binary_name).rfind("TieDirect", 0) == 0;
}

bool is_main_activity(const CarrierClass& cls) {
  return simple_name(cls.binary_name) == "TieDirectActivity";
}

}  // namespace

std::string normalize_keep_class_name(const std::string& name) {
  std::string n = trim(name);
  if (n.size() >= 2 && n.front() == 'L' && n.back() == ';')
    n = n.substr(1, n.size() - 2);
  for (char& c : n)
    if (c == '.') c = '/';
  return n;
}

bool parse_multidex_keep_file(const std::string& path,
                              std::vector<std::string>* keep_classes,
                              Diagnostics& diags) {
  std::ifstream in(path);
  if (!in) {
    diags.error("CLI-303", "--multidex-keep 文件不存在： " + path,
                SourceRange{});
    return false;
  }
  keep_classes->clear();
  std::string line;
  const std::string kPrefix = "-keep class ";
  while (std::getline(in, line)) {
    std::string t = trim(line);
    size_t hash = t.find('#');
    if (hash != std::string::npos) t = trim(t.substr(0, hash));
    if (t.empty()) continue;
    if (t.rfind(kPrefix, 0) != 0) {
      diags.error("CLI-303",
                  "--multidex-keep 只支持 `-keep class <类名>` 一行一类，"
                  "不支持该行： " +
                      t,
                  SourceRange{});
      return false;
    }
    std::string name = trim(t.substr(kPrefix.size()));
    if (name.empty() || name.find(' ') != std::string::npos ||
        name.find('\t') != std::string::npos) {
      diags.error("CLI-303",
                  "--multidex-keep 的类名非法： " + t, SourceRange{});
      return false;
    }
    keep_classes->push_back(normalize_keep_class_name(name));
  }
  return true;
}

namespace {
// 单类引用键集（W7 性能关键）：对只含该类的 CarrierSet 建一次表，
// 取出方法/字段引用的键（与 DexRefTables::ensure_index 同一形态）。
// 子集的引用集 = 各类引用集的并集（build_ref_tables 按类独立收集、
// 按键去重），故装箱时用键集并集计数与精确重算等价，且每类只建一
// 次表（装箱循环内不再重建表）。
bool collect_class_refs(const CarrierClass& cls,
                        std::vector<std::string>* method_keys,
                        std::vector<std::string>* field_keys,
                        Diagnostics& diags) {
  CarrierSet single;
  single.classes.push_back(cls);
  single.dex_version = 38;
  Diagnostics tmp;
  DexRefTables tables = build_ref_tables(single, tmp);
  if (tmp.has_errors()) {
    for (const Diagnostic& d : tmp.items()) diags.report(d);
    return false;
  }
  for (const auto& m : tables.methods) {
    std::string key = m.class_desc;
    key.push_back('\0');
    key += m.name;
    key.push_back('\0');
    key += m.proto;
    method_keys->push_back(std::move(key));
  }
  for (const auto& f : tables.fields) {
    std::string key = f.class_desc;
    key.push_back('\0');
    key += f.name;
    key.push_back('\0');
    key += f.type;
    field_keys->push_back(std::move(key));
  }
  return true;
}
}  // namespace

DexPartStats class_ref_demand(const CarrierClass& cls, Diagnostics& diags) {
  std::vector<std::string> method_keys, field_keys;
  DexPartStats st;
  st.class_count = 1;
  if (!collect_class_refs(cls, &method_keys, &field_keys, diags)) {
    st.method_ref_count = 0;
    st.field_ref_count = 0;
    return st;
  }
  st.method_ref_count = static_cast<uint32_t>(method_keys.size());
  st.field_ref_count = static_cast<uint32_t>(field_keys.size());
  return st;
}

DexPartStats subset_ref_counts(const std::vector<CarrierClass>& classes,
                               Diagnostics& diags) {
  CarrierSet sub;
  sub.classes = classes;
  sub.dex_version = 38;
  Diagnostics tmp;
  DexRefTables tables = build_ref_tables(sub, tmp);
  DexPartStats st;
  st.class_count = classes.size();
  if (tmp.has_errors()) {
    for (const Diagnostic& d : tmp.items()) diags.report(d);
    return st;
  }
  st.method_ref_count = static_cast<uint32_t>(tables.methods.size());
  st.field_ref_count = static_cast<uint32_t>(tables.fields.size());
  return st;
}

DexPartition partition_carriers(const CarrierSet& carriers,
                                const MultidexOptions& opts,
                                Diagnostics& diags) {
  DexPartition out;
  size_t n = carriers.classes.size();
  if (n == 0) return out;
  // ---- 步骤 0：单类自身超限（TD-D-119）。任一类自身需求 ≥ 65,536
  // 即任何 dex 都装不下（每 dex 上限 65,535，见头文件）。
  // 每类只建一次表取引用键集（见 collect_class_refs），后续主 dex
  // 需求与装箱计数都用键集并集，不再重建表。
  std::unordered_map<std::string, std::vector<std::string>> class_methods;
  std::unordered_map<std::string, std::vector<std::string>> class_fields;
  for (const CarrierClass& cls : carriers.classes) {
    std::vector<std::string> mk, fk;
    if (!collect_class_refs(cls, &mk, &fk, diags)) return out;
    if (mk.size() >= kMultidexLimit || fk.size() >= kMultidexLimit) {
      diags.error("TD-D-119",
                  "单类自身引用超限，分包无法拆散一个类： " + cls.binary_name +
                      "（方法引用 " + std::to_string(mk.size()) +
                      "，字段引用 " + std::to_string(fk.size()) + "）",
                  SourceRange{});
      return out;
    }
    class_methods[cls.binary_name] = std::move(mk);
    class_fields[cls.binary_name] = std::move(fk);
  }
  // ---- 步骤 1：建图（无向，边权 = 引用数）。节点按类名排序定序，
  // 全过程不依赖哈希迭代顺序（确定性构建）。
  std::vector<std::string> names;
  for (const CarrierClass& cls : carriers.classes)
    names.push_back(cls.binary_name);
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());
  std::unordered_map<std::string, size_t> index_of;
  for (size_t i = 0; i < names.size(); ++i) index_of[names[i]] = i;
  // weight[a][b]：a 与 b 之间的引用数（无向，只存 a<b）。
  std::map<std::pair<size_t, size_t>, int> weight;
  auto add_edge = [&](size_t a, size_t b, int w) {
    if (a == b || w <= 0) return;
    if (a > b) std::swap(a, b);
    weight[{a, b}] += w;
  };
  std::unordered_map<std::string, const CarrierClass*> by_name;
  for (const CarrierClass& cls : carriers.classes)
    by_name[cls.binary_name] = &cls;
  for (const CarrierClass& cls : carriers.classes) {
    size_t a = index_of[cls.binary_name];
    std::unordered_map<std::string, int> edges;
    if (!cls.super_name.empty()) edges[cls.super_name] += 1;
    for (const std::string& iface : cls.interfaces) edges[iface] += 1;
    for (const CarrierField& f : cls.fields)
      add_descriptor_refs(f.type, edges);
    for (const CarrierMethod& m : cls.methods) {
      add_descriptor_refs(m.descriptor, edges);
      for (const DexRefFixup& fx : m.ref_fixups) {
        if (!fx.class_desc.empty()) {
          // class_desc 是 `L...;` 形描述符，转二进制名。
          std::string target = fx.class_desc;
          if (target.size() >= 2 && target.front() == 'L' &&
              target.back() == ';')
            target = target.substr(1, target.size() - 2);
          edges[target] += 1;
        }
      }
    }
    for (const auto& kv : edges) {
      auto it = index_of.find(kv.first);
      if (it != index_of.end()) add_edge(a, it->second, kv.second);
    }
  }
  auto edge_weight = [&](size_t a, size_t b) {
    if (a == b) return 0;
    if (a > b) std::swap(a, b);
    auto it = weight.find({a, b});
    return it == weight.end() ? 0 : it->second;
  };
  // ---- 步骤 2：定主 dex。强制集 = 启动路径类（主 Activity + 其一
  // 跳邻居，kMainDexOneHop）+ 全部回调载体类 + 用户 keep 类。
  std::set<std::string> main_set;
  size_t activity_idx = names.size();
  for (size_t i = 0; i < names.size(); ++i) {
    if (is_main_activity(*by_name[names[i]])) {
      activity_idx = i;
      break;
    }
  }
  if (activity_idx < names.size()) {
    main_set.insert(names[activity_idx]);
    // 一跳可达（无向邻居）：与主 Activity 直接相邻的类。跳数由
    // kMainDexOneHop 控制（=1）；若真机证伪，改为沿引用图全闭包
    // （把本循环的 hop 上限改为“直至不动点”），不改分包框架。
    std::set<size_t> frontier{activity_idx};
    for (int hop = 0; hop < kMainDexOneHop; ++hop) {
      std::set<size_t> next;
      for (size_t f : frontier) {
        for (size_t i = 0; i < names.size(); ++i) {
          if (i != f && edge_weight(f, i) > 0 &&
              main_set.find(names[i]) == main_set.end()) {
            main_set.insert(names[i]);
            next.insert(i);
          }
        }
      }
      frontier = std::move(next);
    }
  }
  for (const CarrierClass& cls : carriers.classes)
    if (is_carrier_class(cls)) main_set.insert(cls.binary_name);
  for (const std::string& k : opts.keep_classes) {
    if (by_name.find(k) == by_name.end()) {
      diags.error("CLI-303",
                  "--multidex-keep 的类不在本次构建的类表中： " + k,
                  SourceRange{});
      return out;
    }
    main_set.insert(k);
  }
  // 主 dex 强制集自身即超限（TD-D-118，附最大的引用来源）。
  std::vector<CarrierClass> main_classes;
  for (const std::string& nm : main_set) main_classes.push_back(*by_name[nm]);
  {
    // 主 dex 强制集需求 = 各类引用键集的并集大小（与精确重算等价）。
    std::unordered_set<std::string> main_m, main_f;
    for (const CarrierClass& cls : main_classes) {
      for (const std::string& k : class_methods[cls.binary_name])
        main_m.insert(k);
      for (const std::string& k : class_fields[cls.binary_name])
        main_f.insert(k);
    }
    if (main_m.size() > kMultidexLimit - 1 ||
        main_f.size() > kMultidexLimit - 1) {
      // 最大的引用来源：强制集内单类需求最大者。
      std::string biggest;
      size_t biggest_n = 0;
      for (const CarrierClass& cls : main_classes) {
        size_t m = std::max(class_methods[cls.binary_name].size(),
                            class_fields[cls.binary_name].size());
        if (m > biggest_n) {
          biggest_n = m;
          biggest = cls.binary_name;
        }
      }
      diags.error("TD-D-118",
                  "主 dex 装不下启动类：启动路径类 + 全部载体类自身引用已超 "
                  "65,535（方法引用 " +
                      std::to_string(main_m.size()) + "，字段引用 " +
                      std::to_string(main_f.size()) +
                      "；最大的引用来源 " + biggest + "）",
                  SourceRange{});
      return out;
    }
  }
  // ---- 步骤 3：装箱。待分包池按类名排序；每次取与已装箱类引用最
  // 强的类（并列取类名最小者）；加入后任一计数将超 65,535 即封箱。
  std::vector<std::string> pool;
  for (const std::string& nm : names)
    if (main_set.find(nm) == main_set.end()) pool.push_back(nm);
  std::sort(pool.begin(), pool.end());
  std::vector<std::vector<CarrierClass>> boxes;
  std::vector<CarrierClass> current = main_classes;
  // 当前 dex 的引用键集（并集）；装箱时只算新增键数，不重建表。
  std::unordered_set<std::string> cur_m, cur_f;
  for (const CarrierClass& cls : current) {
    for (const std::string& k : class_methods[cls.binary_name])
      cur_m.insert(k);
    for (const std::string& k : class_fields[cls.binary_name])
      cur_f.insert(k);
  }
  auto add_to_current = [&](const CarrierClass& cls) {
    current.push_back(cls);
    for (const std::string& k : class_methods[cls.binary_name])
      cur_m.insert(k);
    for (const std::string& k : class_fields[cls.binary_name])
      cur_f.insert(k);
  };
  while (!pool.empty()) {
    // 取与当前 dex 引用最强的类（并列取类名最小者；pool 已按名排序，
    // 严格大于才替换，保证确定性）。
    size_t best = 0;
    int best_w = -1;
    for (size_t i = 0; i < pool.size(); ++i) {
      size_t ci = index_of[pool[i]];
      int w = 0;
      for (const CarrierClass& in : current)
        w += edge_weight(ci, index_of[in.binary_name]);
      if (w > best_w) {
        best_w = w;
        best = i;
      }
    }
    const CarrierClass& cand = *by_name[pool[best]];
    size_t new_m = 0, new_f = 0;
    for (const std::string& k : class_methods[cand.binary_name])
      if (cur_m.find(k) == cur_m.end()) ++new_m;
    for (const std::string& k : class_fields[cand.binary_name])
      if (cur_f.find(k) == cur_f.end()) ++new_f;
    if (cur_m.size() + new_m > kMultidexLimit - 1 ||
        cur_f.size() + new_f > kMultidexLimit - 1) {
      // 封箱：当前 dex 定稿，开新 dex（新 dex 从该类起装）。
      boxes.push_back(current);
      current.clear();
      cur_m.clear();
      cur_f.clear();
      add_to_current(cand);
    } else {
      add_to_current(cand);
    }
    pool.erase(pool.begin() + static_cast<long>(best));
  }
  boxes.push_back(current);  // 末箱（首箱即主 dex）定稿。
  // ---- 步骤 4：校验。 ----
  std::set<std::string> seen;
  for (const auto& box : boxes) {
    Diagnostics tmp;
    DexPartStats d = subset_ref_counts(box, tmp);
    if (tmp.has_errors()) {
      for (const Diagnostic& item : tmp.items()) diags.report(item);
      return out;
    }
    if (d.method_ref_count > kMultidexLimit - 1 ||
        d.field_ref_count > kMultidexLimit - 1) {
      diags.error("TD-D-119",
                  "分包后仍有 dex 引用超限（内部错误，分包算法须修）：方法 " +
                      std::to_string(d.method_ref_count) + "，字段 " +
                      std::to_string(d.field_ref_count),
                  SourceRange{});
      return DexPartition{};
    }
    for (const CarrierClass& cls : box) {
      if (!seen.insert(cls.binary_name).second) {
        diags.error("TD-D-120",
                    "同一类出现在两个 dex： " + cls.binary_name,
                    SourceRange{});
        return DexPartition{};
      }
    }
  }
  for (const std::string& nm : main_set) {
    bool in_main = false;
    for (const CarrierClass& cls : boxes[0])
      if (cls.binary_name == nm) in_main = true;
    if (!in_main) {
      diags.error("TD-D-118", "主 dex 缺启动类： " + nm, SourceRange{});
      return DexPartition{};
    }
  }
  // ---- 步骤 5：输出。 ----
  for (const auto& box : boxes) {
    CarrierSet cs;
    cs.classes = box;
    cs.dex_version = carriers.dex_version;
    out.dexes.push_back(std::move(cs));
    Diagnostics tmp;
    DexPartStats d = subset_ref_counts(box, tmp);
    out.stats.push_back(d);
  }
  for (const CarrierClass& cls : out.dexes[0].classes)
    out.main_dex_classes.push_back(cls.binary_name);
  std::sort(out.main_dex_classes.begin(), out.main_dex_classes.end());
  return out;
}

}  // namespace tiedirect
