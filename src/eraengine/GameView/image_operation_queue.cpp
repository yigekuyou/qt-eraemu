/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "image_operation_queue.h"
#include "resource_image_provider.h"

#include <array>
#include <cstddef>

namespace imageops {
namespace {
struct Queue {
    static constexpr std::size_t capacity = 16;
    std::array<std::function<void()>, capacity> entries;
    std::size_t head = 0;
    std::size_t count = 0;
    unsigned batchDepth = 0;
};
thread_local Queue* active;
} // namespace

Batch::Batch() {
    static thread_local Queue queue;
    active = &queue;
    ++queue.batchDepth;
}

Batch::~Batch() {
    if (active->batchDepth == 1) complete();
    if (--active->batchDepth == 0) active = nullptr;
}

void complete() {
    Queue* const queue = active;
    if (!queue) return;
    while (queue->count > 0) {
        auto next = std::exchange(queue->entries[queue->head], {});
        queue->head = (queue->head + 1) % Queue::capacity;
        --queue->count;
        next();
    }
}

void submit(std::function<void()> operation) {
    if (!active || active->batchDepth == 0) {
        invoke(std::move(operation));
        return;
    }
    auto& queue = *active;
    queue.entries[(queue.head + queue.count) % Queue::capacity] = std::move(operation);
    if (++queue.count == Queue::capacity) complete();
}

PrintImageResult resolvePrintImage(const PrintImage& image) {
    complete();
    PrintImageResult result;
    result.missingResource = !image.resource.isEmpty()
        && !ResourceImageProvider::pinImage(image.resource, image.retain);
    result.missingAlternate = !image.alternate.isEmpty()
        && !ResourceImageProvider::pinImage(image.alternate, image.retain);
    if (image.needsIntrinsicSize) {
        int width = 0, height = 0;
        if (ResourceImageProvider::intrinsicSize(image.resource, width, height))
            result.intrinsicSize = QSize(width, height);
    }
    return result;
}

} // namespace imageops
