// Backward-compatible videoParams suffix. Never infer frame output from hwdec-current.
export function stripHardwareOutputSuffix(parts: string[]): string[] {
  const start = parts.length - 5;
  return (start === 15 || start === 23) && parts[start] === 'hw1' ? parts.slice(0, start) : parts;
}

export function parseHardwareOutputObservation(parts: string[], load: number, surface: number):
  'active' | 'fallback' | 'unavailable' | undefined {
  const start = parts.length - 5;
  if ((start !== 15 && start !== 23) || parts[start] !== 'hw1' || (start === 23 && parts[15] !== 'dv1')) return undefined;
  if (!Number.isSafeInteger(load) || load <= 0 || !Number.isSafeInteger(surface) || surface <= 0 ||
      parts[start + 2] !== String(load) || parts[start + 3] !== String(surface)) return undefined;
  const state = parts[start + 1];
  if (state === 'policy-disabled' && parts[start + 4] === '0') return 'unavailable';
  const epoch = Number(parts[start + 4]);
  if (!Number.isSafeInteger(epoch) || epoch <= 0 || String(epoch) !== parts[start + 4] || parts[14] !== 'vulkan') return undefined;
  if (state === 'hardware') return 'active';
  if (state === 'software') return 'fallback';
  return undefined;
}
