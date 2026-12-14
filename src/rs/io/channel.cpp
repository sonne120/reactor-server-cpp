#include "rs/io/channel.hpp"

#include "rs/io/event_loop.hpp"

#include <cassert>

namespace rs {

Channel::~Channel()
{
    assert(!handling_);
    assert(!added_ || !loop_->hasChannel(this));
}

void Channel::update()
{
    added_ = true;
    loop_->updateChannel(this);
}

void Channel::remove()
{
    added_ = false;
    loop_->removeChannel(this);
}

void Channel::handleEvent()
{
    if (tied_) {
        if (const std::shared_ptr<void> guard = tie_.lock()) dispatch();
        return;
    }
    dispatch();
}

void Channel::dispatch()
{
    handling_ = true;
    if ((ready_ & ev::Hangup) && !(ready_ & ev::Readable)) {
        if (closeCb_) closeCb_();
    }
    if (ready_ & ev::Error) {
        if (errorCb_) errorCb_();
    }
    if (ready_ & (ev::Readable | ev::Hangup)) {
        if (readCb_) readCb_();
    }
    if (ready_ & ev::Writable) {
        if (writeCb_) writeCb_();
    }
    handling_ = false;
}

} // namespace rs
