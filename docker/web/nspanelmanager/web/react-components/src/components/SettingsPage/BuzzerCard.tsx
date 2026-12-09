import { useState } from "react";
import { useFormContext, useWatch } from "react-hook-form";
import { useRtttlPlayer } from "../../lib/rtttlPlayer";
import { BUZZER_EVENTS } from "./buzzer";
import { PiezoToggle, RtttlSoundField } from "../common/RtttlSoundField";
import { Card } from "../common/layout";
import type { SettingsFormValues } from "./form";

/** The buzzer sound for each panel event, with presets and a preview played in the browser. */
export function BuzzerCard() {
  const player = useRtttlPlayer();
  const [piezo, setPiezo] = useState(true);
  const { control } = useFormContext<SettingsFormValues>();
  const touch = useWatch({ control, name: "buzzer_sound_touch" }) ?? "";

  return (
    <Card title="Buzzer sounds">
      <p className="mb-2 text-sm opacity-80">
        Sonoff NSPanels only. Panels make no sound unless you choose one here, except the timer, which plays the Alarm unless you change it. Each panel also has a buzzer mute switch in Home Assistant.
      </p>
      {BUZZER_EVENTS.map((event) => (
        <RtttlSoundField
          key={event.name}
          name={event.name}
          label={event.label}
          hint={event.hint}
          blankLabel={event.blankLabel}
          presets={event.presets}
          player={player}
          piezo={piezo}
          // A blank "scene activated" plays the touch sound, so that's what its preview plays.
          fallback={event.name === "buzzer_sound_scene_activated" ? touch : undefined}
        />
      ))}
      <PiezoToggle piezo={piezo} onChange={setPiezo} />
    </Card>
  );
}
