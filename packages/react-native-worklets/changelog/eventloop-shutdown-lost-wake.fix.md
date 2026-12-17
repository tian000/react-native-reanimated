Fixed a lost-wakeup shutdown race in `EventLoop::run()` that could leave the detached timeout thread blocked indefinitely.
