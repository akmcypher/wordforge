#pragma once
#include <atomic>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
namespace wf {
// A vector kept in shared chunks of N elements. Copying it shares the chunks, so a copy
// costs one pointer per chunk. A copy that changes copies only the chunks it changes
// (copy-on-write); reading never copies. Layouts keep their lines in it, so that a
// composition can continue from a copy of a layout that is still shown, sharing every page
// it does not change.
//
// Different copies may be read and changed on different threads (each chunk is changed
// only by the one copy that owns it alone); one object, like a std::vector, is not.
// References to elements stay valid until the vector is next changed.
template <class T, std::size_t N = 128> class ChunkedVector {
    static_assert(N > 0);
    using Chunk = std::vector<T>;

  public:
    using value_type = T;
    using size_type = std::size_t;
    static constexpr std::size_t chunkSize = N;
    class const_iterator {
      public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using reference = const T &;
        using pointer = const T *;
        const_iterator() = default;
        const_iterator(const ChunkedVector *vector, std::size_t index)
            : vector_(vector), index_(index) {}
        reference operator*() const {
            return (*vector_)[index_];
        }
        pointer operator->() const {
            return &**this;
        }
        reference operator[](difference_type n) const {
            return *(*this + n);
        }
        const_iterator &operator++() {
            ++index_;
            return *this;
        }
        const_iterator operator++(int) {
            auto old = *this;
            ++index_;
            return old;
        }
        const_iterator &operator--() {
            --index_;
            return *this;
        }
        const_iterator operator--(int) {
            auto old = *this;
            --index_;
            return old;
        }
        const_iterator &operator+=(difference_type n) {
            index_ = static_cast<std::size_t>(static_cast<difference_type>(index_) + n);
            return *this;
        }
        const_iterator &operator-=(difference_type n) {
            return *this += -n;
        }
        friend const_iterator operator+(const_iterator i, difference_type n) {
            return i += n;
        }
        friend const_iterator operator+(difference_type n, const_iterator i) {
            return i += n;
        }
        friend const_iterator operator-(const_iterator i, difference_type n) {
            return i -= n;
        }
        friend difference_type operator-(const const_iterator &a, const const_iterator &b) {
            return static_cast<difference_type>(a.index_) - static_cast<difference_type>(b.index_);
        }
        friend bool operator==(const const_iterator &a, const const_iterator &b) {
            return a.index_ == b.index_;
        }
        friend auto operator<=>(const const_iterator &a, const const_iterator &b) {
            return a.index_ <=> b.index_;
        }

      private:
        const ChunkedVector *vector_ = nullptr;
        std::size_t index_ = 0;
    };
    using iterator = const_iterator;
    // A run of elements, for range-for. (Not std::ranges::subrange: Qt's moc reads this
    // header and failed to parse <ranges> with GCC 13's library on Ubuntu.)
    struct Range {
        const_iterator first, last;
        const_iterator begin() const {
            return first;
        }
        const_iterator end() const {
            return last;
        }
        bool empty() const {
            return first == last;
        }
    };

    ChunkedVector() = default;
    ChunkedVector(std::initializer_list<T> values) {
        for (const auto &value : values)
            push_back(value);
    }
    // Moving leaves the source empty (std::vector's moves do too, but are not required to).
    ChunkedVector(const ChunkedVector &) = default;
    ChunkedVector &operator=(const ChunkedVector &) = default;
    ChunkedVector(ChunkedVector &&other) noexcept
        : chunks_(std::move(other.chunks_)), size_(std::exchange(other.size_, 0)) {
        other.chunks_.clear();
    }
    ChunkedVector &operator=(ChunkedVector &&other) noexcept {
        if (this != &other) {
            chunks_ = std::move(other.chunks_);
            other.chunks_.clear();
            size_ = std::exchange(other.size_, 0);
        }
        return *this;
    }

    std::size_t size() const {
        return size_;
    }
    bool empty() const {
        return !size_;
    }
    const T &operator[](std::size_t i) const {
        return (*chunks_[i / N])[i % N];
    }
    const T &at(std::size_t i) const {
        if (i >= size_)
            throw std::out_of_range("ChunkedVector index out of range");
        return (*this)[i];
    }
    const T &front() const {
        return (*this)[0];
    }
    const T &back() const {
        return (*this)[size_ - 1];
    }
    const_iterator begin() const {
        return {this, 0};
    }
    const_iterator end() const {
        return {this, size_};
    }
    // Element `i`, to be changed; its chunk is copied first if another vector shares it.
    T &edit(std::size_t i) {
        if (i >= size_)
            throw std::out_of_range("ChunkedVector index out of range");
        return (*own(i / N))[i % N];
    }
    // Element `i` moved out when this vector alone holds its chunk, else a copy. Element
    // `i` must not be read again.
    T take(std::size_t i) {
        auto &chunk = chunks_.at(i / N);
        if (alone(chunk))
            return std::move((*chunk)[i % N]);
        return (*chunk)[i % N];
    }

    void reserve(std::size_t) {}
    void clear() {
        chunks_.clear();
        size_ = 0;
    }
    void push_back(const T &value) {
        append().push_back(value);
        ++size_;
    }
    void push_back(T &&value) {
        append().push_back(std::move(value));
        ++size_;
    }
    template <class... Args> T &emplace_back(Args &&...args) {
        auto &chunk = append();
        chunk.emplace_back(std::forward<Args>(args)...);
        ++size_;
        return chunk.back();
    }
    void pop_back() {
        resize(size_ - 1);
    }
    void resize(std::size_t size) {
        resize(size, T{});
    }
    void resize(std::size_t size, const T &value) {
        if (size >= size_) {
            while (size_ < size)
                push_back(value);
            return;
        }
        size_ = size;
        chunks_.resize((size + N - 1) / N);
        // A chunk still shared keeps its later elements until it is copied.
        if (size % N && alone(chunks_.back()))
            trim(*chunks_.back(), size % N);
    }
    // Splits off the elements from `at`: this vector keeps [0, at), and the result has this
    // vector's size with [at, size) at their indices; its elements before `at` must not
    // be read. Only the chunk holding `at` is split, by moving its later elements out when
    // this vector alone holds it, so neither vector copies an element it keeps.
    ChunkedVector splitAt(std::size_t at) {
        ChunkedVector tail;
        if (at >= size_)
            return tail;
        const auto first = at / N, offset = at % N;
        tail.size_ = size_;
        tail.chunks_.resize(chunks_.size());
        for (auto c = first + (offset ? 1 : 0); c < chunks_.size(); ++c)
            tail.chunks_[c] = std::move(chunks_[c]);
        if (offset) {
            auto &kept = chunks_[first];
            if (alone(kept)) {
                auto moved = std::make_shared<Chunk>();
                moved->reserve(N);
                moved->resize(offset); // placeholders, never read
                const auto count = std::min(N, size_ - first * N);
                for (auto k = offset; k < count; ++k)
                    moved->push_back(std::move((*kept)[k]));
                trim(*kept, offset);
                tail.chunks_[first] = std::move(moved);
            } else {
                tail.chunks_[first] = kept;
            }
        }
        size_ = at;
        chunks_.resize((at + N - 1) / N);
        return tail;
    }
    // Appends `source`'s elements [first, last), taken as by take(). Where this vector's
    // size and `first` line up (equal modulo N), whole chunks are shared, not copied.
    void appendFrom(ChunkedVector &source, std::size_t first, std::size_t last) {
        if (size_ % N == first % N) {
            while (first < last && first % N)
                push_back(source.take(first++));
            while (first < last && (last - first >= N || last == source.size_)) {
                const auto count = std::min(N, last - first);
                chunks_.push_back(source.chunks_.at(first / N));
                size_ += count;
                first += count;
            }
        }
        while (first < last)
            push_back(source.take(first++));
    }
    // Chunks this vector shares with another (for tests and measurement).
    std::size_t sharedChunks() const {
        std::size_t shared = 0;
        for (const auto &chunk : chunks_)
            shared += chunk.use_count() > 1;
        return shared;
    }
    bool operator==(const ChunkedVector &other) const {
        if (size_ != other.size_)
            return false;
        for (std::size_t i = 0; i < size_; ++i)
            if (!((*this)[i] == other[i]))
                return false;
        return true;
    }

  private:
    // Whether this vector alone holds `chunk`, so it may change it. Another copy, perhaps on
    // another thread, may have just let it go: the fence orders that copy's last reads of
    // the chunk before this vector's changes (use_count() itself is a relaxed load).
    static bool alone(const std::shared_ptr<Chunk> &chunk) {
        if (chunk.use_count() != 1)
            return false;
        std::atomic_thread_fence(std::memory_order_acquire);
        return true;
    }
    static void trim(Chunk &chunk, std::size_t count) {
        if (chunk.size() > count)
            chunk.erase(chunk.begin() + static_cast<std::ptrdiff_t>(count), chunk.end());
    }
    // Chunk `c`, held by this vector alone and holding only its own elements.
    std::shared_ptr<Chunk> &own(std::size_t c) {
        auto &chunk = chunks_[c];
        const auto count = std::min(N, size_ - c * N);
        if (!alone(chunk)) {
            auto copy = std::make_shared<Chunk>();
            copy->reserve(N);
            copy->assign(chunk->begin(), chunk->begin() + static_cast<std::ptrdiff_t>(count));
            chunk = std::move(copy);
        } else {
            trim(*chunk, count);
        }
        return chunk;
    }
    Chunk &append() {
        if (size_ % N == 0) {
            auto chunk = std::make_shared<Chunk>();
            chunk->reserve(N);
            chunks_.push_back(std::move(chunk));
            return *chunks_.back();
        }
        return *own(size_ / N);
    }
    std::vector<std::shared_ptr<Chunk>> chunks_;
    std::size_t size_ = 0;
};
} // namespace wf
