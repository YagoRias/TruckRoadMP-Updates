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
        let coord = self.coord_for(x, z);
        self.cells.entry(coord).or_default().push(player_id);
    }

    /// Finds all player IDs in the cells covering the given AOI radius
    pub fn query_nearby(&self, x: f64, z: f64, radius: f32) -> Vec<u32> {
        let mut results = Vec::new();
        let r_cells = ((radius as f64) / self.cell_size).ceil() as i32;
        let center = self.coord_for(x, z);

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let cell_coord = GridCoord {
                    gx: center.gx + dx,
                    gz: center.gz + dz,
                };
                if let Some(players) = self.cells.get(&cell_coord) {
                    results.extend_from_slice(players);
                }
            }
        }

        results
    }
}
