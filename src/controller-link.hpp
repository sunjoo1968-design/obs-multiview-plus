#pragma once
#include <util/platform.h>
#include <QJsonArray>
#include <QSet>
#include <cmath>

namespace linkview {
inline void *symbol(const char *module, const char *name) {
    auto *m = obs_get_module(module);
    return m ? os_dlsym(obs_get_module_lib(m), name) : nullptr;
}
inline QJsonObject take(obs_data_t *data) {
    if (!data)
        return {};
    auto result = QJsonDocument::fromJson(obs_data_get_json(data)).object();
    obs_data_release(data);
    return result;
}
inline QJsonObject controller(int me = -1, int camera = -1, const QByteArray &expected = {}) {
    using Fn = obs_data_t *(*)(int, int, const char *);
    auto fn = reinterpret_cast<Fn>(symbol("sj-controller", "sj_controller_multiview_v1"));
    return fn ? take(fn(me, camera, expected.constData())) : QJsonObject{};
}
inline bool tally(QSet<QString> &pgm, QSet<QString> &pvw) {
    using Fn = obs_data_t *(*)(obs_source_t *);
    auto fn = reinterpret_cast<Fn>(symbol("sj-tally", "tally_bridge_root_snapshot"));
    if (!fn)
        return false;
    auto read = [fn](obs_source_t *root, QSet<QString> &out) {
        if (!root)
            return false;
        auto data = take(fn(root));
        obs_source_release(root);
        if (!data["visible"].isArray())
            return false;
        for (auto v : data["visible"].toArray())
            out.insert(v.toObject()["name"].toString());
        return true;
    };
    auto *bus = obs_get_output_source(0);
    return read(bus ? bus : obs_frontend_get_current_scene(), pgm) &&
           (!obs_frontend_preview_program_mode_active() || read(obs_frontend_get_current_preview_scene(), pvw));
}
} // namespace linkview