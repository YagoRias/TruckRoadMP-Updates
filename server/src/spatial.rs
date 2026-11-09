use std::collections::HashMap;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct GridCoord {
    pub gx: i32,
    pub gz: i32,
}

pub struct SpatialGrid {
    cell_size: f64,
    cells: HashMap<GridCoord, Vec<u32>>,
}

impl SpatialGrid {
    pub fn new(cell_size: f64) -> Self {
        Self {
            cell_size: if cell_size <= 1.0 { 500.0 } else { cell_size },
            cells: HashMap::new(),
        }
    }

    pub fn clear(&mut self) {
        self.cells.clear();
    }

    pub fn coord_for(&self, x: f64, z: f64) -> GridCoord {
        GridCoord {
            gx: (x / self.cell_size).floor() as i32,
            gz: (z / self.cell_size).floor() as i32,
        }
    }

    pub fn insert(&mut self, player_id: u32, x: f64, z: f64) {
        if !x.is_finite() || !z.is_finite() {
            return;
        }
        let coord = self.coord_for(x, z);
        self.cells.entry(coord).or_default().push(player_id);
    }

    /// Finds all player IDs in the cells covering the given AOI radius
    pub fn query_nearby(&self, x: f64, z: f64, radius: f32) -> Vec<u32> {
        if !x.is_finite() || !z.is_finite() || !radius.is_finite() || radius <= 0.0 {
            return Vec::new();
        }
        let mut results = Vec::new();
        let r_cells = ((radius as f64) / self.cell_size).ceil().min(50.0) as i32;
        let center = self.coord_for(x, z);

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let cell_coord = GridCoord {
                    gx: center.gx.saturating_add(dx),
                    gz: center.gz.saturating_add(dz),
                };
                if let Some(players) = self.cells.get(&cell_coord) {
                    results.extend_from_slice(players);
                }
            }
        }

        results
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_spatial_grid_bounds_and_nan_safety() {
        let mut grid = SpatialGrid::new(500.0);
        grid.insert(1, f64::NAN, 0.0);
        grid.insert(2, 0.0, f64::INFINITY);
        grid.insert(3, 100.0, 200.0);

        let nearby_nan = grid.query_nearby(f64::NAN, 0.0, 500.0);
        assert!(nearby_nan.is_empty(), "NaN query must return empty");

        let nearby_neg_r = grid.query_nearby(100.0, 200.0, -50.0);
        assert!(nearby_neg_r.is_empty(), "Negative radius query must return empty");

        let nearby_valid = grid.query_nearby(100.0, 200.0, 500.0);
        assert_eq!(nearby_valid, vec![3], "Valid query must return only player 3");
    }

    #[test]
    fn test_spatial_grid_negative_coordinates() {
        let mut grid = SpatialGrid::new(500.0);
        grid.insert(10, -1250.0, -3750.0);
        assert_eq!(grid.coord_for(-1250.0, -3750.0), GridCoord { gx: -3, gz: -8 });

        let found = grid.query_nearby(-1200.0, -3700.0, 100.0);
        assert_eq!(found, vec![10]);
    }
}
