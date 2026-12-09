import { useState } from "react";
import { get, useFormContext, useWatch, type FieldValues } from "react-hook-form";
import { parseRtttl, type RtttlResult, type ToneStep } from "../../lib/rtttl";
import { isAudioSupported, useRtttlPlayer } from "../../lib/rtttlPlayer";

// The RTTTL sound field shared by the Buzzer sounds card and the to-do list form: a preset dropdown, the
// RTTTL text (checked as it is typed, the same rules as the API) and a preview played in the browser.
// It needs a react-hook-form context holding a string at `name`.

export type Preset = { id: string; name: string; rtttl: string };

export const BLANK = "blank";
export const CUSTOM = "custom";

export type Player = ReturnType<typeof useRtttlPlayer>;

/** The dropdown choice for a stored value: BLANK, CUSTOM or a preset id. */
export function choiceForPresets(presets: readonly Preset[], rtttl: string): string {
  if (rtttl === "") {
    return BLANK;
  }
  return presets.find((preset) => preset.rtttl === rtttl)?.id ?? CUSTOM;
}

export const parse = (rtttl: string): RtttlResult | null => (rtttl === "" ? null : parseRtttl(rtttl));

export function describe(steps: readonly ToneStep[], durationMs: number): string {
  return steps.every(([frequency]) => frequency === 0) ? "Silent." : `Plays for ${formatDuration(durationMs)}.`;
}

function formatDuration(ms: number): string {
  return ms < 1000 ? `${ms} ms` : `${(ms / 1000).toFixed(ms < 10000 ? 2 : 1)} s`;
}

/** The "make the preview sound like the buzzer" checkbox, or a note when the browser can't play previews. */
export function PiezoToggle({ piezo, onChange }: { piezo: boolean; onChange: (piezo: boolean) => void }) {
  return isAudioSupported() ? (
    <label className="label text-sm">
      <input type="checkbox" className="checkbox checkbox-accent checkbox-sm" checked={piezo} onChange={(event) => onChange(event.target.checked)} />
      Make the preview sound like the panel's buzzer (approximate)
    </label>
  ) : (
    <p className="text-sm opacity-60">This browser can't play the preview.</p>
  );
}

export function RtttlSoundField({
  name,
  label,
  hint,
  blankLabel,
  presets,
  player,
  piezo,
  fallback,
}: {
  name: string;
  label: string;
  hint: string;
  /** What the dropdown calls a blank setting */
  blankLabel: string;
  presets: readonly Preset[];
  player: Player;
  piezo: boolean;
  /** What plays when the field is blank, if not silence: previewed in its place. */
  fallback?: string;
}) {
  const {
    register,
    setValue,
    setFocus,
    control,
    formState: { errors },
  } = useFormContext<FieldValues>();
  const value = (useWatch({ control, name }) as string | undefined) ?? "";
  // "Custom" stays chosen while the text still matches a preset, so a preset can be edited.
  const [custom, setCustom] = useState(false);
  const choice = custom ? CUSTOM : choiceForPresets(presets, value);

  const parsed = parse(value);
  const error = parsed && !parsed.ok ? parsed.error : (get(errors, name)?.message as string | undefined);

  const preview = value === "" && fallback !== undefined ? parse(fallback) : parsed;
  const steps = preview?.ok ? preview.steps : null;

  const choose = (selected: string) => {
    setCustom(selected === CUSTOM);
    if (selected === CUSTOM) {
      setFocus(name);
      return;
    }
    const rtttl = selected === BLANK ? "" : (presets.find((preset) => preset.id === selected)?.rtttl ?? "");
    setValue(name, rtttl, { shouldDirty: true, shouldValidate: true });
    if (player.playing === name) {
      player.stop();
    }
  };

  const playing = player.playing === name;
  const previewLabel = playing ? `Stop the ${label.toLowerCase()} preview` : `Preview the ${label.toLowerCase()} sound`;

  return (
    <div className="mb-3 w-full">
      <label htmlFor={`${name}-choice`} className="block mb-1 text-sm font-medium">
        {label}
      </label>
      <div className="flex flex-wrap md:flex-nowrap gap-2">
        <select id={`${name}-choice`} className="select md:w-56 shrink-0" value={choice} onChange={(change) => choose(change.target.value)}>
          <option value={BLANK}>{blankLabel}</option>
          {presets.map((preset) => (
            <option key={preset.id} value={preset.id}>
              {preset.name}
            </option>
          ))}
          <option value={CUSTOM}>Custom…</option>
        </select>
        <div className="join w-full">
          <input
            id={name}
            type="text"
            aria-label={`${label} RTTTL`}
            className="input w-full join-item font-mono"
            maxLength={255}
            spellCheck={false}
            autoComplete="off"
            placeholder={choice === CUSTOM ? "name:d=4,o=6,b=63:c,e,g" : ""}
            aria-invalid={error !== undefined}
            aria-describedby={`${name}-message`}
            {...register(name, {
              setValueAs: (raw) => raw ?? "",
              validate: (raw) => {
                const result = parse(raw ?? "");
                return result === null || result.ok || result.error;
              },
            })}
          />
          <button
            type="button"
            className="btn btn-accent join-item"
            aria-label={previewLabel}
            title={previewLabel}
            disabled={!steps || !isAudioSupported()}
            onClick={() => (playing ? player.stop() : steps && player.play(name, steps, { piezo }))}
          >
            <span className={`mdi ${playing ? "mdi-stop" : "mdi-play"}`} />
          </button>
        </div>
      </div>
      <p id={`${name}-message`} className={`mt-1 text-sm ${error ? "text-error" : "opacity-60"}`}>
        {error ?? `${hint}${parsed?.ok ? ` ${describe(parsed.steps, parsed.durationMs)}` : ""}`}
      </p>
    </div>
  );
}
