import { create } from "zustand";

/** What the add/edit entity forms read an existing entity or scene from. The Room layout card loads the row into it before it opens a form. */
export interface IEntityOrSceneData {
  id: number;
  friendly_name: string;
  type: "scene" | "entity";
  entity_type: string;
  controller: string;
  controlled_by_nspanel_main_page: boolean;
  step_size?: number;
  scene_type?: string;
}

interface IRoomEntities {
  entities: IEntityOrSceneData[];
  scenes: IEntityOrSceneData[];
  /** Adds or replaces one entity or scene. */
  upsertEntity: (entity: IEntityOrSceneData) => void;
  upsertScene: (scene: IEntityOrSceneData) => void;
}

export const useRoomEntitiesStore = create<IRoomEntities>((set) => ({
  entities: [],
  scenes: [],
  upsertEntity: (entity: IEntityOrSceneData) => {
    set((state) => ({ entities: [...state.entities.filter((existing) => existing.id !== entity.id), entity] }));
  },
  upsertScene: (scene: IEntityOrSceneData) => {
    set((state) => ({ scenes: [...state.scenes.filter((existing) => existing.id !== scene.id), scene] }));
  },
}));
