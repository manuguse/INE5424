#ifndef MESSAGE_HPP
#define MESSAGE_HPP

#include <cstring>   // for memcpy
#include <vector>    // for std::vector

template <typename Channel>
class Message {
public:
    static const unsigned int MAX_SIZE = 1500;

    Message() : _size(0), _data(MAX_SIZE) {}

    Message(unsigned int size) {
        _data.reserve(size);
    }

    Message(const void* data, unsigned int size) : _data(MAX_SIZE) {
        set(data, size);
    }

    void set(const void* data, unsigned int size) {
        _size = (size > MAX_SIZE) ? MAX_SIZE : size;
        std::memcpy(_data.data(), data, _size);
    }

    const void* data() const { return _data.data(); }
    void* data() { return _data.data(); }
    unsigned int size() const { return _size; }
    void autosize(unsigned int used_len) { _size = (used_len > MAX_SIZE) ? MAX_SIZE : used_len; }

private:
    unsigned int _size;
    std::vector<char> _data;
};

#endif // MESSAGE_HPP
