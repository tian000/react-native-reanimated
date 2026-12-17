Fixed a race in `AnimationFrameBatchinator` where a callback registered concurrently with frame batch extraction could be stranded without a pending frame request.
