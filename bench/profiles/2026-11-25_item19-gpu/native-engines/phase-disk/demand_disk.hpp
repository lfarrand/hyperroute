// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace demand_disk {
using U = std::uint32_t;
using Value = std::uint16_t;
struct Observation { U site, maximum; };
struct Batch {
    std::vector<U> sites, tiles, centres;
    std::vector<int> offsets;
    std::vector<Value> values;
};
std::vector<Value> evaluate(const Batch& batch);

template<class T>
void save(const std::string& path, const std::vector<T>& values) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    if (!values.empty()) out.write(reinterpret_cast<const char*>(values.data()), values.size()*sizeof(T));
    out.close();
}

struct Study {
    static constexpr int side = 8;
    std::array<std::vector<Observation>,4> history;
    std::vector<Observation> demand;
    std::unordered_map<U, Value> predicted;
    int train = -1, test = -1, net = -1;
    long long epoch = -1;
    U ordinal = 0, hits = 0;

    template<class Disk>
    void start_test(int group, int nx, int ny, int radius, const Disk& disk, const Value* occupancy) {
        test = group;
        const int width = side + 2*radius;
        const int pitch = (nx + side-1)/side;
        Batch batch;
        for (auto row : history.at(group)) batch.sites.push_back(row.site);
        std::sort(batch.sites.begin(), batch.sites.end());
        batch.sites.erase(std::unique(batch.sites.begin(),batch.sites.end()),batch.sites.end());
        for (const auto& offset : disk) batch.offsets.push_back(offset.dy*width + offset.dx);
        std::unordered_map<U,U> bases;
        for (auto site : batch.sites) {
            const int x = site % nx, y = site / nx;
            if (x < radius || y < radius || x >= nx-radius || y >= ny-radius)
                throw std::logic_error("previous interior demand outside grid");
            const U tile = (y/side)*pitch + x/side;
            if (!bases.contains(tile)) {
                if (batch.values.size() + std::size_t(width)*width > std::numeric_limits<U>::max())
                    throw std::length_error("tile input exceeds 32-bit indexing");
                bases[tile] = static_cast<U>(batch.values.size());
                batch.tiles.push_back(tile);
                for (int j=0; j<width; ++j) for (int i=0; i<width; ++i) {
                    const int xx = x/side*side - radius+i, yy = y/side*side - radius+j;
                    batch.values.push_back(xx>=0 && yy>=0 && xx<nx && yy<ny ? occupancy[std::size_t(yy)*nx+xx] : 0);
                }
            }
            batch.centres.push_back(bases.at(tile) + (radius+y%side)*width + radius+x%side);
        }
        const auto answers = batch.sites.empty() ? std::vector<Value>{} : evaluate(batch);
        if (answers.size()!=batch.sites.size()) throw std::logic_error("incomplete forecast");
        for (std::size_t i=0; i<answers.size(); ++i) predicted.emplace(batch.sites[i],answers[i]);
        const std::string stem = "forecast-"+std::to_string(group);
        save(stem+".sites",batch.sites); save(stem+".tiles",batch.tiles);
        save(stem+".centres",batch.centres); save(stem+".offsets",batch.offsets);
        save(stem+".values",batch.values); save(stem+".answers",answers);
        std::fprintf(stderr,"hr_forecast_batch %d %u %d %d %d %d %lld %zu %zu %zu %zu\n",
            group,ordinal,net,nx,ny,radius,epoch,batch.sites.size(),batch.tiles.size(),batch.values.size(),disk.size());
    }

    int apply(int actual_net, long long actual_epoch, U site, int scalar) {
        if (actual_epoch!=epoch || net!=actual_net) throw std::logic_error("changed active occupancy snapshot");
        Observation obs{site,static_cast<U>(scalar)};
        if (train >= 0) history.at(train).push_back(obs);
        if (test < 0) return scalar;
        demand.push_back(obs);
        const auto found = predicted.find(site);
        if (found == predicted.end()) return scalar;
        if (found->second != scalar) throw std::logic_error("Metal live occupancy differs");
        ++hits;
        return found->second;
    }
    void finish() {
        if (train >= 0) {
            save("forecast-"+std::to_string(train)+".previous",history.at(train));
            std::fprintf(stderr,"hr_forecast_train %d %u %d %lld %zu\n",train,ordinal,net,epoch,history.at(train).size());
        }
        if (test >= 0) {
            save("forecast-"+std::to_string(test)+".actual",demand);
            std::fprintf(stderr,"hr_forecast_test %d %u %zu %u\n",test,ordinal,demand.size(),hits);
        }
        train = test = -1;
        demand.clear(); predicted.clear(); hits = 0;
    }
};
}
