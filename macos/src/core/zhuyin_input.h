#pragma once

#include <memory>

struct KeyInput;
class TextClient;

// Each IMK client owns its composition. Only the read-only dictionary is shared.
class ZhuyinInput
{
  public:
    ZhuyinInput();
    ~ZhuyinInput();
    bool Handle(const KeyInput &input, TextClient &client);
    bool Composing() const;
    void Finish(TextClient *client);

  private:
    struct State;
    std::unique_ptr<State> state_;
};
