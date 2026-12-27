import Select, { type OptionProps } from "react-select";
import { type ClassNamesConfig, type GroupBase } from "react-select";
import { useAvailableEntitiesStore } from "../../../stores/AvailableEntitiesStore";
import { type IOptionType } from "../../../stores/AvailableEntitiesStore";
import { FormProvider, useForm, useWatch } from "react-hook-form";
import { zodResolver } from "@hookform/resolvers/zod";
import z from "zod";
import { useRoomEntitiesStore } from "../../../stores/RoomEntitiesStore";
import { useEffect, useState } from "react";
import { parseRtttl } from "../../../lib/rtttl";
import { useRtttlPlayer } from "../../../lib/rtttlPlayer";
import { PiezoToggle, RtttlSoundField, type Preset } from "../../common/RtttlSoundField";
import { PRESETS } from "../../SettingsPage/buzzer";
import { Notify } from "../..//NSPanelToastContainer";
import { useNameSuggestion } from "../useNameSuggestion";

/** A list as GET /rest/entities/todos has it. Its name and sounds are the same in every room. */
interface TodoList {
  home_assistant_name: string;
  friendly_name: string;
  added_sound: string;
  reminder_sound: string;
  reminder_interval_minutes: number;
  pin_seconds: number;
  rooms: { id: number; friendly_name: string }[];
}

// The to-do sounds (TODO_SOUNDS_PLAN.md 3.1). Blank sound = silent. The server checks the same limits.
export const TODO_SOUND_DEFAULTS = { added_sound: "", reminder_sound: "", reminder_interval_minutes: 15, pin_seconds: 60 };

const rtttlSound = z.string().superRefine((value, context) => {
  const result = value === "" ? null : parseRtttl(value);
  if (result && !result.ok) {
    context.addIssue({ code: "custom", message: result.error });
  }
});

const ADDED_PRESETS: readonly Preset[] = [PRESETS.chime, PRESETS.confirm, PRESETS.rising, PRESETS.saved, PRESETS.tick, PRESETS.pip];
const REMINDER_PRESETS: readonly Preset[] = [PRESETS.rising, PRESETS.chime, PRESETS.confirm, PRESETS.saved, PRESETS.tick, PRESETS.pip];

const schema = z.object({
  id: z.number().nullable(),
  type: z.string(),
  entity_type: z.string(),
  room_id: z.number(),
  friendly_name: z.string().min(1),
  controller: z.string(),
  home_assistant_name: z.string().min(1),
  added_sound: rtttlSound,
  reminder_sound: rtttlSound,
  reminder_interval_minutes: z.number().int().min(1).max(240),
  pin_seconds: z.number().int().min(0).max(600),
});
export type TodoFormData = z.infer<typeof schema>;

const CustomOption: React.FC<OptionProps<IOptionType>> = ({ innerProps, isDisabled, isFocused, isSelected, children, data }) => {
  if (isDisabled) {
    return null;
  }

  return (
    <div {...innerProps} className={`p-1 ${isSelected ? "bg-primary/20 rounded-sm" : ""} ${isFocused ? "bg-primary/20 rounded-sm" : ""}`}>
      <span className={`mdi ${data.icon} me-2`}></span>
      {children}
    </div>
  );
};

const select_components = {
  Option: CustomOption,
};

const MultiStep_AddEditEntity_Step3_Todo = ({
  controller,
  room_id,
  id,
  onComplete,
  placement,
}: {
  id?: number;
  controller: string;
  room_id: number;
  /** The old entities page and slot. Left out by the Room layout card, which places a row by the room order alone. */
  onComplete?: () => void;
  /** Where a new entity goes in a custom-ordered room (D13). Only sent when the room asks. */
  placement?: "group" | "end";
}) => {
  const form = useForm<TodoFormData>({
    resolver: zodResolver(schema),
    mode: "onChange",
    defaultValues: {
      id: id ?? null,
      controller: controller,
      type: "entity",
      entity_type: "todo",
      room_id: room_id,
      home_assistant_name: "",
      ...TODO_SOUND_DEFAULTS,
    },
  });
  const player = useRtttlPlayer();
  const [piezo, setPiezo] = useState(true);
  // Null until loaded. A list can't be picked before that: saving it with this form's defaults would reset it everywhere.
  const [lists, setLists] = useState<TodoList[] | null>(null);
  const [loadError, setLoadError] = useState(false);
  const {
    handleSubmit,
    register,
    reset,
    getValues,
    setValue,
    control,
    formState: { isValid },
  } = form;
  const suggestName = useNameSuggestion({
    room_id,
    controller,
    id,
    getName: () => getValues("friendly_name"),
    setName: (name) => setValue("friendly_name", name, { shouldValidate: true, shouldDirty: true }),
  });

  useEffect(() => {
    let current = true;
    fetch("/rest/entities/todos")
      .then(async (response) => {
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        const data = await response.json();
        if (current) setLists(data.todo_lists);
      })
      .catch(() => {
        if (current) setLoadError(true);
      });
    return () => {
      current = false;
    };
  }, []);

  const findList = (name: string) => lists?.find((list) => list.home_assistant_name === name);
  const rooms = findList(useWatch({ control, name: "home_assistant_name" }))?.rooms ?? [];

  /** Shows the picked list's own name and sounds, or the defaults for one that isn't in NSPM yet. */
  function pickList(option: IOptionType | null) {
    const previous = findList(getValues("home_assistant_name"));
    const picked = option ? findList(option.value) : undefined;
    setValue("home_assistant_name", option ? option.value : "", { shouldValidate: true });
    if (picked || previous) {
      const { added_sound, reminder_sound, reminder_interval_minutes, pin_seconds } = picked ?? TODO_SOUND_DEFAULTS;
      setValue("added_sound", added_sound, { shouldValidate: true });
      setValue("reminder_sound", reminder_sound, { shouldValidate: true });
      setValue("reminder_interval_minutes", reminder_interval_minutes, { shouldValidate: true });
      setValue("pin_seconds", pin_seconds, { shouldValidate: true });
      setValue("friendly_name", picked?.friendly_name ?? "", { shouldValidate: true });
    }
    if (!picked) suggestName(option);
  }

  function getCookie(name: string) {
    let cookieValue = "";
    if (document.cookie && document.cookie !== "") {
      const cookies = document.cookie.split(";");
      for (let i = 0; i < cookies.length; i++) {
        const cookie = cookies[i].trim();
        if (cookie.substring(0, name.length + 1) === name + "=") {
          cookieValue = decodeURIComponent(cookie.substring(name.length + 1));
          break;
        }
      }
    }
    return cookieValue;
  }

  useEffect(() => {
    if (id != null) {
      const entityData = useRoomEntitiesStore.getState().entities.find((entity) => entity.id == id);
      // Lists saved before the sounds existed have none of these keys.
      reset(entityData ? { ...TODO_SOUND_DEFAULTS, ...entityData } : entityData);
    }
  }, [id, useRoomEntitiesStore.getState().entities]);

  function saveEntity(data: TodoFormData) {
    // PUT request using fetch with error handling
    fetch("/rest/entities/todos", {
      credentials: "same-origin",
      method: "PUT",
      mode: "same-origin",
      headers: { "Content-Type": "application/json", "X-CSRFToken": getCookie("csrftoken") },
      body: JSON.stringify({ ...data, ...(placement ? { placement } : {}) }),
    })
      .then(async (response) => {
        const data = await response.json();

        // check for error response
        if (!response.ok) {
          // get error message from body or default to response status
          const error = (data && data.message) || response.status;
          return Promise.reject(error);
        }
        onComplete?.();
      })
      .catch((error) => {
        // setErrorMessage(error);
        Notify({ message: `Error saving entity. Error: ${error}`, level: "error", duration: 10000 });
      });
  }

  const classNames: ClassNamesConfig<IOptionType, false, GroupBase<IOptionType>> = {
    control: (state) => `${state.isFocused ? "border" : "border-0"} border-accent p-2.5 text-sm rounded-box bg-base-300 rounded-md`,
    menu: () => "bg-base-300 p-2.5 rounded-box",
    option: (state) => `p-1 ${state.isSelected ? "bg-primary/20 rounded-sm" : ""} ${state.isFocused ? "bg-primary/20 rounded-sm" : ""}`,
  };

  return (
    <form onSubmit={handleSubmit(saveEntity)}>
      <input type="hidden" {...register("id")} />
      <input type="hidden" {...register("controller")} />
      <input type="hidden" {...register("type")} />
      <input type="hidden" {...register("entity_type")} />
      <input type="hidden" {...register("room_id")} />

      <div className="w-full">
        {controller == "home_assistant" && (
          <div className="mb-4">
            <label className="block mb-2 text-sm font-medium">Home Assistant entity</label>
            <Select<IOptionType>
              options={useAvailableEntitiesStore
                .getState()
                .home_assistant_options.filter((option) => option.value.startsWith("todo."))}
              classNames={classNames}
              onChange={pickList}
              isDisabled={lists === null}
              unstyled
              components={select_components}
              value={useAvailableEntitiesStore.getState().home_assistant_options.find((option) => option.value === getValues("home_assistant_name"))}
              styles={{
                input: (base) => ({
                  ...base,
                  "input:focus": {
                    boxShadow: "none",
                  },
                }),
                // On mobile, the label will truncate automatically, so we want to
                // override that behaviour.
                multiValueLabel: (base) => ({
                  ...base,
                  whiteSpace: "normal",
                  overflow: "visible",
                }),
                control: (base) => ({
                  ...base,
                  transition: "none",
                }),
              }}
            />
            {loadError && (
              <p role="alert" className="mt-2 text-sm text-error">
                Couldn't load the to-do lists' settings, so the list can't be changed. Close this and try again.
              </p>
            )}
          </div>
        )}

        <p className="mb-4 text-sm opacity-80">
          The name and sounds apply everywhere this list appears{rooms.length > 0 ? `: ${rooms.map((room) => room.friendly_name).join(", ")}` : ""}.
        </p>

        <div className="flex justify-center mb-4 duration-500 transition-transform ease-linear">
          {/* Name */}
          <div className="w-full">
            <label htmlFor="add_new_todo_name" className="block mb-2 text-sm font-medium">
              Name
            </label>
            <div className="flex flex-row-reverse">
              <input
                className="outline-none bg-base-300 border-neutral rounded-md border focus:ring-0 focus:border-accent block flex-1 min-w-0 w-full text-sm p-2.5 peer/search_text"
                type="text"
                id="add_new_todo_name"
                {...register("friendly_name")}
                required
              />
            </div>
          </div>
        </div>

      </div>

      <FormProvider {...form}>
        <fieldset className="mt-4">
          <legend className="block mb-1 text-sm font-medium">Sounds</legend>
          <p className="mb-2 text-sm opacity-80">Sounds play on the panels of the rooms this list is in. Leave a sound empty for silence.</p>
          <RtttlSoundField name="added_sound" label="When items are added" hint="Played when new items appear on the list." blankLabel="Off" presets={ADDED_PRESETS} player={player} piezo={piezo} />
          <RtttlSoundField name="reminder_sound" label="Reminder" hint="Played when the list has open items and nothing has changed for a while." blankLabel="Off" presets={REMINDER_PRESETS} player={player} piezo={piezo} />
          <PiezoToggle piezo={piezo} onChange={setPiezo} />
          <div className="flex flex-wrap gap-4 mt-2">
            <div>
              <label htmlFor="todo_reminder_interval_minutes" className="block mb-1 text-sm font-medium">
                Remind after (minutes without progress)
              </label>
              <input id="todo_reminder_interval_minutes" type="number" min={1} max={240} step={1} className="input" {...register("reminder_interval_minutes", { valueAsNumber: true })} />
            </div>
            <div>
              <label htmlFor="todo_pin_seconds" className="block mb-1 text-sm font-medium">
                Hold the list's screensaver card for (seconds, 0 = don't)
              </label>
              <input id="todo_pin_seconds" type="number" min={0} max={600} step={1} className="input" {...register("pin_seconds", { valueAsNumber: true })} />
            </div>
          </div>
        </fieldset>
      </FormProvider>

      <div className="flex mt-4 justify-end items-center">
        <button type="submit" className="btn btn-info" disabled={!isValid}>
          Save
        </button>
      </div>
    </form>
  );
};

export default MultiStep_AddEditEntity_Step3_Todo;
