"""Which DRC findings the route bar and the count sheet count as copper findings (M7b's exit check 4)."""

from typing import Any

from d1demo import bartable


def test_the_copper_types_are_exit_check_fours() -> None:
    assert set(bartable.COPPER_TYPES) == {
        "clearance",
        "shorting_items",
        "tracks_crossing",
        "hole_clearance",
        "track_dangling",
        "via_dangling",
        "copper_edge_clearance",
        "holes_co_located",
        "hole_to_hole",
        "via_diameter",
        "annular_width",
        "drill_out_of_range",
        "starved_thermal",
    }
    assert set(bartable.COPPER_TYPES) >= bartable.ANY_SEVERITY_TYPES


def test_a_starved_thermal_error_makes_a_row_worse_than_the_board_as_shipped() -> None:
    shipped: dict[str, Any] = {"drc": {"by_type": {}, "errors_by_type": {}}}
    row: dict[str, Any] = {
        "drc": {"by_type": {"starved_thermal": 1}, "errors_by_type": {"starved_thermal": 1}}
    }
    assert bartable.copper_worse(shipped, row) == {"starved_thermal": [1, 0]}


def test_a_board_that_ships_with_drill_errors_is_not_worse_for_having_them_still() -> None:
    drills: dict[str, Any] = {
        "drc": {"by_type": {"drill_out_of_range": 410}, "errors_by_type": {"drill_out_of_range": 410}}
    }
    assert bartable.copper_worse(drills, drills) == {}
