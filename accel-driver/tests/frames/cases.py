"""Reload the production code for each independent history. Use the PC C runtime for byte copies."""
import ctypes as c
import _ctypes
from pathlib import Path
import statistics
import sys
import time

path, patched, source = sys.argv[1:]
patched = int(patched)
lines = Path(source).read_text().splitlines()
crt = c.CDLL('msvcrt')
def load():
    lib = c.CDLL(path)
    lib.init(crt.memcpy, crt.memset, crt.memcmp)
    return lib

names = """
plain_frames_and_alpha_are_visible
equal_frames_skip_writes
failed_transactions_leave_no_partial_picture
full_surfaces_swap_in_order
failed_nested_locks_preserve_the_first
failed_copies_preserve_the_base
owners_do_not_share_a_lock
a_transaction_cannot_interrupt_a_worker
bad_extents_are_refused
row_comparison_can_be_disabled
owner_changes_during_display_force_refresh
unknown_formats_and_short_replies_are_refused
mode_changes_invalidate_history
traces_belong_to_the_lock
unused
startup_fallback_stops_on_publication
a_fourcc_is_not_a_lock_depth
only_an_apparent_io_error_vetoes_unlock
reshape_cannot_retarget_pixels
a_reused_address_has_no_stroke
an_old_stroke_cannot_follow_a_new_owner
row_debt_stays_with_the_owner
six_surfaces_keep_their_pending_strokes
invalid_unlock_supersedes_a_stroke
a_stroke_uses_the_swapped_base
failed_capture_keeps_row_debt
another_surface_cannot_borrow_rows
one_column_is_visible
a_second_swap_cannot_repeat_a_stroke
a_stroke_during_a_full_lock_survives
a_new_lock_cancels_an_old_candidate
failed_shape_does_not_move_pixels
failed_fill_cannot_publish_a_partial_frame
successive_strokes_accumulate
a_retired_surface_cannot_take_back_the_display
a_reader_pins_the_whole_picture
padded_rows_keep_the_last_byte
a_full_swap_before_display_keeps_the_stroke
two_strokes_cannot_modify_the_active_reader
replayed_pixels_reach_the_next_lock
a_partly_overwritten_spare_is_not_reused_as_a_base
a_transaction_cannot_write_through_the_reader
identical_strokes_skip_output_but_alpha_counts
shrinking_after_unlock_keeps_the_drawing_region
disjoint_strokes_leave_intervening_rows_alone
failed_stroke_input_does_not_replay_an_old_candidate
a_grown_buffer_paints_only_its_shape
a_shrunken_surface_with_a_grown_buffer_paints_nothing
a_screen_sized_box_paints_only_its_parts
the_shaped_desktop_is_still_a_whole_frame
pictures_arriving_during_the_wait_are_shown_once
a_stopped_panel_never_stops_the_desktop
without_panel_timing_nothing_waits
only_the_requested_mode_query_can_change_once
an_opaque_black_trial_leaves_the_worker_picture_intact
a_finished_padded_store_preserves_alpha_and_the_next_swap
failed_trial_reads_leave_locked_swaps_working
cancelling_during_staging_keeps_the_old_picture_and_expiry_restores_normal_copies
""".strip().splitlines()
failures=[]
for n,name in enumerate(names,1):
    if n==15 or not patched and 7<=n<=18: continue
    lib=load()
    result=lib.test(n)
    _ctypes.FreeLibrary(lib._handle)
    expect=not patched and n not in (29,34,35,36,37,38,39,41,46)
    if bool(result)!=expect: failures.append(n)
    print('test_'+name, 'pass' if not result else f'failed {result} {lines[result-1].strip()}')
if patched:
    for n,name in enumerate("""
off_a_transaction_behaves_as_before
a_composed_frame_waits_for_the_other_writer
an_older_locked_picture_never_covers_a_composed_one
a_failed_frame_is_owed_and_ends_the_scan_after_20_seconds
a_plane_resource_is_not_an_empty_update
a_composed_frame_waits_for_the_beam
two_window_server_restarts_in_a_minute_end_the_scan
slow_restarts_do_not_end_the_scan
a_clipped_pointer_moves_and_restores_the_latest_pixels
an_early_pipe_retries_without_the_panel_lock
live_disable_reverts_to_full_cpu_pictures
an_uncertain_store_never_authorizes_a_read
a_missing_publication_redraws_every_row
three_pictures_inside_one_refresh_show_the_newest
a_changed_mode_retires_the_lease_before_refusal
a_failed_show_never_requeues_an_older_locked_picture
the_switch_waits_for_the_pause_between_two_pictures
a_screen_that_refuses_a_switch_gets_no_more
a_place_the_panel_has_just_left_is_not_drawn_into
the_answer_comes_before_the_copy_and_no_picture_overtakes_another
a_late_copy_that_fails_lets_go_and_off_means_copy_first
a_late_copy_never_covers_a_swap_made_after_the_answer
a_failing_late_copy_gives_way_to_the_next_picture
a_failed_late_copy_is_tried_again
the_light_goes_off_with_a_black_picture_and_comes_back
""".split(),101):
        lib=load()
        result=lib.test(n)
        _ctypes.FreeLibrary(lib._handle)
        if result: failures.append(n)
        print('test_'+name, 'pass' if not result else f'failed {result} {lines[result-1].strip()}')
    for compare in (0,1):
        for seed in (17,9031):
            lib=load()
            result=lib.randomFrames(seed,compare)
            _ctypes.FreeLibrary(lib._handle)
            print('test_random_frames_match_full_copies',seed,compare,result)
            if result: failures.append(('random',result))
for mode,name in enumerate(('stroke','sparse','dense','dense_no_compare','full_then_stroke','reader_pair','solid_stroke')):
    lib=load()
    totals=(c.c_uint64*4)()
    assert not lib.bench(mode,0,totals)
    assert not lib.bench(mode,12,totals)
    times=[]
    for _ in range(7):
        start=time.perf_counter_ns()
        assert not lib.bench(mode,100,totals)
        times.append((time.perf_counter_ns()-start)/100000)
    print('patched' if patched else 'live',name,round(statistics.median(times),2),'us',*[v//100 for v in totals])
    _ctypes.FreeLibrary(lib._handle)
if failures: raise AssertionError(failures)

