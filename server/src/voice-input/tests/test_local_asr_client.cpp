#include "voice-input/local_asr_client.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#define CHECK(cond)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            std::cerr << "CHECK failed: " #cond " at line " << __LINE__ << "\\n";                                     \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main()
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "msime-local-asr-client-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "model");
    {
        std::ofstream manifest(root / "model" / "msime-model.json");
        manifest << R"({"kind":"online_transducer","files":{},"hotwords":"native"})";
    }
    CHECK(LocalAsrClient::ModelDirectoryInstalled((root / "model").string()));
    CHECK(!LocalAsrClient::ModelDirectoryInstalled((root / "missing").string()));

    std::vector<std::string> partials;
    std::string finished;
    {
        LocalAsrClient client((root / "model").string(), "zh-cn",
                              [&](const std::string &text) { partials.push_back(text); });
        CHECK(client.Start());
        std::vector<float> samples(1000, 0.25f);
        client.PushFloatSamples(samples.data(), samples.size());
        samples.assign(500, -0.25f);
        client.PushFloatSamples(samples.data(), samples.size());
        finished = client.Finish();
        CHECK(client.LastError().empty());
    }
    CHECK(finished == "final 1500");
    CHECK(!partials.empty() && partials.back() == "partial 1500");

    {
        LocalAsrClient client((root / "model").string(), "zh-cn");
        CHECK(client.Start());
        std::vector<float> samples(1600, 0.0f);
        client.PushFloatSamples(samples.data(), samples.size());
        client.Cancel();
        CHECK(client.Finish().empty());
        // A cancelled helper acknowledges cancel and can be reused without
        // spawning/reloading another process.
        CHECK(client.PrepareIdle(std::chrono::milliseconds(800)));
        CHECK(client.IsReusable());
        CHECK(client.Start());
        samples.assign(500, 0.25f);
        client.PushFloatSamples(samples.data(), samples.size());
        CHECK(client.Finish() == "final 500");
        CHECK(client.LastError().empty());
    }

    {
        std::vector<std::string> reuse_partials;
        LocalAsrClient client((root / "model").string(), "zh-cn",
                              [&](const std::string &text) { reuse_partials.push_back(text); });
        for (int round = 0; round < 2; ++round)
        {
            CHECK(client.Start());
            std::vector<float> samples(1000, 0.25f);
            client.PushFloatSamples(samples.data(), samples.size());
            const std::string final = client.Finish();
            CHECK(final == "final 1000");
            CHECK(client.LastError().empty());
            CHECK(client.IsReusable());
        }
        CHECK(reuse_partials.size() >= 2 && reuse_partials.back() == "partial 1000");
    }

    std::filesystem::remove_all(root);
    std::cout << "PASS local asr client protocol\\n";
    return 0;
}
