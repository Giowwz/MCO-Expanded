#pragma once

// Keep ownership through attacks/jumps; finish only after five clean idle samples.
class BashBlockRelease
{
public:
    bool Observe(bool known, bool held, bool busy, bool clean)
    {
        if (!known || held || busy || !clean) {
            _cleanSamples = 0;
            return false;
        }
        return ++_cleanSamples >= 5;
    }
private:
    int _cleanSamples = 0;
};
