use std::collections::HashSet;
use std::ops::RangeInclusive;

use crate::ir::location::LocationDescriptor;

/// Maps emitted guest-address ranges back to their location descriptors.
///
/// Upstream owner: `backend/block_range_information.{h,cpp}`.
pub struct BlockRangeInformation<P> {
    block_ranges: Vec<(RangeInclusive<P>, LocationDescriptor)>,
}

impl<P> Default for BlockRangeInformation<P> {
    fn default() -> Self {
        Self {
            block_ranges: Vec::new(),
        }
    }
}

impl<P> BlockRangeInformation<P>
where
    P: Copy + Ord,
{
    pub fn add_range(&mut self, range: RangeInclusive<P>, location: LocationDescriptor) {
        self.block_ranges.push((range, location));
    }

    pub fn clear_cache(&mut self) {
        self.block_ranges.clear();
    }

    pub fn invalidate_ranges(&mut self, ranges: &[RangeInclusive<P>]) -> HashSet<LocationDescriptor> {
        let mut erase_locations = HashSet::new();
        if ranges.is_empty() {
            return erase_locations;
        }
        // The upstream ARM64 port kept invalidated ranges forever (upstream
        // has an efficiency TODO for this).  A long game session or repeated
        // dsm_gm app switches accumulates thousands of dead entries, making
        // every later code invalidation scan an ever-growing list.  The
        // corresponding basic blocks are already removed from the JIT, so the
        // stale interval records can safely be dropped here.
        // Sort and merge the invalidation ranges so a batch of small writes
        // (common while an app loader copies a new MRP) is scanned once
        // instead of rescanning every live block for every write.
        let mut intervals: Vec<(P, P)> = ranges
            .iter()
            .filter_map(|range| {
                let start = *range.start();
                let end = *range.end();
                if start <= end { Some((start, end)) } else { None }
            })
            .collect();
        intervals.sort_by(|a, b| a.0.cmp(&b.0));
        let mut merged: Vec<(P, P)> = Vec::with_capacity(intervals.len());
        for (start, end) in intervals {
            if let Some(last) = merged.last_mut() {
                if start <= last.1 {
                    if end > last.1 {
                        last.1 = end;
                    }
                    continue;
                }
            }
            merged.push((start, end));
        }
        self.block_ranges.retain(|(block_interval, descriptor)| {
            let mut invalidated = false;
            for &(start, end) in &merged {
                if *block_interval.start() <= end && start <= *block_interval.end() {
                    erase_locations.insert(*descriptor);
                    invalidated = true;
                    break;
                }
            }
            !invalidated
        });
        erase_locations
    }

    #[cfg(test)]
    pub fn ranges(&self) -> &[(RangeInclusive<P>, LocationDescriptor)] {
        &self.block_ranges
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn invalidation_uses_the_complete_block_interval() {
        let mut information = BlockRangeInformation::<u32>::default();
        let descriptor = LocationDescriptor::new(0x1000);
        information.add_range(0x1000..=0x100f, descriptor);

        assert_eq!(
            information.invalidate_ranges(&[0x1008..=0x1008]),
            HashSet::from([descriptor])
        );
    }

    #[test]
    fn invalidation_collects_each_overlapping_descriptor_once() {
        let mut information = BlockRangeInformation::<u64>::default();
        let first = LocationDescriptor::new(0x1000);
        let second = LocationDescriptor::new(0x2000);
        information.add_range(0x1000..=0x101f, first);
        information.add_range(0x2000..=0x201f, second);

        assert_eq!(
            information.invalidate_ranges(&[0x1008..=0x2008, 0x1000..=0x1000]),
            HashSet::from([first, second])
        );
        // Invalidated blocks are gone from the JIT, so their range records
        // must not remain to slow down future invalidations.
        assert!(information.ranges().is_empty());
    }

    #[test]
    fn clear_cache_removes_all_registered_ranges() {
        let mut information = BlockRangeInformation::<u32>::default();
        information.add_range(1..=4, LocationDescriptor::new(1));
        information.clear_cache();
        assert!(information.ranges().is_empty());
    }
}
