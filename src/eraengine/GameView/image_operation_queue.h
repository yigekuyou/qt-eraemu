/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEVIEW_IMAGE_OPERATION_QUEUE_H
#define ERAENGINE_GAMEVIEW_IMAGE_OPERATION_QUEUE_H

#include <QSize>
#include <QString>
#include <functional>
#include <utility>

// The interpreter owns mutable images. The GUI consumes published snapshots.
namespace imageops {

class Batch {
public:
    Batch();
    ~Batch();
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
};

void complete();

// Synchronous FIFO entry. Draining first avoids allocating a callable for
// operations that must return a value or publish a console effect immediately.
template<class Operation>
decltype(auto) invoke(Operation&& operation) {
    complete();
    return std::forward<Operation>(operation)();
}

// A queued operation owns all arguments and has no result or error to deliver
// back to the script. Submit after determining the script-visible result.
void submit(std::function<void()> operation);

struct PrintImage {
    QString resource;
    QString alternate;
    bool retain = false;
    bool needsIntrinsicSize = false;
};

struct PrintImageResult {
    QSize intrinsicSize;
    bool missingResource = false;
    bool missingAlternate = false;
};

// Ordered image lookup for an output slot. The request owns the operands and
// the result is returned before the caller lays out and commits that slot.
PrintImageResult resolvePrintImage(const PrintImage& image);

} // namespace imageops
#endif
