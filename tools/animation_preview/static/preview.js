import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';

const ui = Object.fromEntries([...document.querySelectorAll('[id]')].map(node => [node.id, node]));
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x151c1c);
scene.add(new THREE.GridHelper(32, 64, 0x5b6256, 0x2c3633));
scene.add(new THREE.HemisphereLight(0xffead1, 0x526477, 2.0));
for (const [color, intensity, position] of [[0xffe3c0, 2.8, [-3, 5, 4]], [0xb9d9ff, 2.0, [3, 3, -5]]]) {
    const light = new THREE.DirectionalLight(color, intensity);
    light.position.set(...position);
    scene.add(light);
}

const camera = new THREE.PerspectiveCamera(38, 1, 0.02, 150);
let renderer;
try {
    renderer = new THREE.WebGLRenderer({ antialias: true });
} catch (error) {
    ui.status.textContent = 'WebGL could not start. Enable hardware acceleration or try another browser.';
    throw error;
}
renderer.setPixelRatio(Math.min(window.devicePixelRatio, 2));
renderer.toneMapping = THREE.ACESFilmicToneMapping;
ui.viewport.append(renderer.domElement);
const controls = new OrbitControls(camera, renderer.domElement);
controls.enableDamping = true;
const resize = () => {
    const { clientWidth, clientHeight } = ui.viewport;
    renderer.setSize(clientWidth, clientHeight, false);
    camera.aspect = clientWidth / clientHeight;
    camera.updateProjectionMatrix();
};
new ResizeObserver(resize).observe(ui.viewport);

const library = [];
let bananaAvailable = false;
let selected;
let active;
let request;
let position = 0;
let playing = false;

function fitCamera(box, modelMode) {
    const center = box.getCenter(new THREE.Vector3());
    const extent = box.getSize(new THREE.Vector3());
    const distance = Math.max(extent.y, extent.x * 0.8, extent.z * 0.76, 1) * 1.65;
    controls.target.copy(center);
    const view = new THREE.Vector3(-0.8, 0.34, modelMode ? 1.1 : -1.1).normalize();
    camera.position.copy(center).addScaledVector(view, distance);
    controls.update();
    controls.saveState();
}
fitCamera(new THREE.Box3(new THREE.Vector3(-0.5, 0, -0.5), new THREE.Vector3(0.5, 2, 0.5)), false);

function dispose(root) {
    const resources = new Set();
    root.traverse(object => {
        if (object.geometry) resources.add(object.geometry);
        if (object.skeleton) resources.add(object.skeleton);
        if (!object.material) return;
        for (const material of [object.material].flat()) {
            resources.add(material);
            for (const value of Object.values(material)) if (value?.isTexture) resources.add(value);
        }
    });
    for (const item of resources) item.dispose();
}

function skeletonPreview(clip) {
    const root = new THREE.Group();
    const joints = clip.rest.map(() => new THREE.Vector3());
    const rotations = clip.rest.map(() => new THREE.Quaternion());
    const parents = clip.rest.map(bone => bone.parent);
    const edges = parents.flatMap((parent, child) => parent < 0 ? [] : [parent, child]);
    const positions = new THREE.BufferAttribute(new Float32Array(joints.length * 3), 3);
    const segments = new THREE.BufferAttribute(new Float32Array(edges.length * 3), 3);
    const dotGeometry = new THREE.BufferGeometry().setAttribute('position', positions);
    const lineGeometry = new THREE.BufferGeometry().setAttribute('position', segments);
    const dots = new THREE.Points(dotGeometry, new THREE.PointsMaterial({ color: 0xffffba, size: 0.026 }));
    const lines = new THREE.LineSegments(lineGeometry, new THREE.LineBasicMaterial({ color: 0xe9ae67 }));
    dots.frustumCulled = lines.frustumCulled = false;
    root.add(dots, lines);
    const duration = (clip.frames.length - 1) / clip.fps;
    const tempPosition = new THREE.Vector3();
    const tempRotation = new THREE.Quaternion();
    const up = new THREE.Vector3(0, 1, 0);

    function show(time) {
        const floatingFrame = Math.min(time * clip.fps, clip.frames.length - 1);
        const index = Math.floor(floatingFrame);
        const from = clip.frames[index];
        const to = clip.frames[Math.min(index + 1, clip.frames.length - 1)];
        const alpha = floatingFrame - index;
        const applied = new Set();
        function world(index) {
            if (applied.has(index)) return;
            const parent = parents[index];
            const [x, y, z, w, qx, qy, qz] = from[index];
            const next = to[index];
            const joint = joints[index].set(x, y, z).lerp(tempPosition.set(next[0], next[1], next[2]), alpha);
            const rotation = rotations[index].set(qx, qy, qz, w).normalize();
            rotation.slerp(tempRotation.set(next[4], next[5], next[6], next[3]).normalize(), alpha);
            if (parent >= 0) {
                world(parent);
                joint.applyQuaternion(rotations[parent]).add(joints[parent]);
                rotation.premultiply(rotations[parent]);
            }
            positions.setXYZ(index, joint.x, joint.y, joint.z);
            applied.add(index);
        }
        for (let joint = 0; joint < joints.length; joint++) world(joint);
        for (const [vertex, joint] of edges.entries()) {
            const v = joints[joint];
            segments.setXYZ(vertex, v.x, v.y, v.z);
        }
        positions.needsUpdate = segments.needsUpdate = true;
        const motion = clip.root_motion[index];
        if (motion) {
            const next = clip.root_motion[index + 1] ?? motion;
            root.position.set(motion[0], motion[1], motion[2]).lerp(tempPosition.set(next[0], next[1], next[2]), alpha);
            root.quaternion.setFromAxisAngle(up, THREE.MathUtils.lerp(motion[3], next[3], alpha));
        }
    }
    show(0);
    const restBounds = new THREE.Box3().setFromPoints(joints);
    const box = restBounds.clone();
    for (const motion of clip.root_motion) {
        const offset = new THREE.Vector3(motion[0], motion[1], motion[2]);
        box.expandByPoint(restBounds.min.clone().add(offset));
        box.expandByPoint(restBounds.max.clone().add(offset));
    }
    return { root, show, box, duration, details: `${clip.rest.length} joints · ${clip.frames.length} frames` };
}

async function bananaPreview(buffer) {
    const { scene: root, animations } = await new GLTFLoader().parseAsync(buffer, '/');
    if (!animations.length) {
        dispose(root);
        throw new Error('The generated model had no animation tracks.');
    }
    const mixer = new THREE.AnimationMixer(root);
    const clip = animations[0];
    const action = mixer.clipAction(clip).play();
    function show(time) {
        action.time = Math.min(time, Math.max(0, clip.duration - 0.00001));
        mixer.update(0);
    }
    const box = new THREE.Box3();
    for (const fraction of [0, 0.25, 0.5, 0.75, 1]) {
        show(clip.duration * fraction);
        root.updateMatrixWorld(true);
        box.expandByObject(root, true);
    }
    show(0);
    return { root, show, box, duration: clip.duration, details: 'Textured retarget · local Banana Agent' };
}

function displayLibrary() {
    const query = ui.search.value.trim().toLowerCase();
    const character = ui.character.value;
    const matches = library.filter(clip => (!character || clip.character === character) &&
        `${clip.name} ${clip.label} ${clip.bundle}`.toLowerCase().includes(query));
    matches.sort((a, b) => Number(Boolean(b.label)) - Number(Boolean(a.label)));
    const visible = matches.slice(0, 250);
    ui.results.textContent = matches.length > visible.length
        ? `${visible.length} of ${matches.length} clips · narrow your search` : `${matches.length} matching clips`;
    const panel = document.createDocumentFragment();
    for (const clip of visible) {
        const button = document.createElement('button');
        button.className = 'clip';
        button.type = 'button';
        button.setAttribute('aria-current', String(selected?.id === clip.id));
        button.textContent = clip.label || clip.name;
        const meta = document.createElement('small');
        meta.textContent = `${clip.character} · ${clip.label ? clip.name : clip.bundle}`;
        button.append(meta);
        button.addEventListener('click', () => selectClip(clip));
        panel.append(button);
    }
    ui.library.replaceChildren(panel);
}

function setPlaying(value) {
    playing = value && Boolean(active);
    ui.play.textContent = playing ? 'Pause' : 'Play';
}

function setTime(seconds) {
    if (!active) return;
    position = THREE.MathUtils.clamp(seconds, 0, active.duration);
    active.show(position);
    ui.timeline.value = position;
    ui.clock.value = `${position.toFixed(2)} / ${active.duration.toFixed(2)} s`;
}

async function selectClip(clip) {
    if (!clip) return;
    selected = clip;
    const canRetarget = bananaAvailable && clip.character === 'c0000' && Boolean(clip.label);
    ui.mode.options[1].disabled = !canRetarget;
    if (!canRetarget) ui.mode.value = 'skeleton';
    const mode = ui.mode.value;
    displayLibrary();
    ui.identifier.textContent = `${clip.character} / ${clip.name}`;
    ui['clip-title'].textContent = clip.label || clip.name;
    request?.abort();
    const current = new AbortController();
    request = current;
    setPlaying(false);
    if (active) {
        scene.remove(active.root);
        dispose(active.root);
        active = undefined;
    }
    ui.play.disabled = ui.timeline.disabled = ui.reset.disabled = true;
    ui.status.textContent = mode === 'banana' ? 'Baking the textured rig…' : 'Decoding HKX…';
    try {
        const result = await fetch(`/api/clip/${clip.id}/${mode}`, { signal: current.signal });
        if (!result.ok) throw new Error((await result.json()).error);
        const preview = mode === 'banana'
            ? await bananaPreview(await result.arrayBuffer()) : skeletonPreview(await result.json());
        if (current.signal.aborted) {
            dispose(preview.root);
            return;
        }
        active = preview;
        scene.add(preview.root);
        fitCamera(preview.box, mode === 'banana');
        ui.timeline.max = Math.max(preview.duration, 0.001);
        ui.play.disabled = ui.timeline.disabled = preview.duration === 0;
        ui.reset.disabled = false;
        ui.status.textContent = preview.details;
        setTime(0);
        setPlaying(preview.duration > 0);
    } catch (error) {
        if (!current.signal.aborted) ui.status.textContent = error.message;
    }
}

ui.search.addEventListener('input', displayLibrary);
ui.character.addEventListener('change', displayLibrary);
ui.mode.addEventListener('change', () => selectClip(selected));
ui.reset.addEventListener('click', () => controls.reset());
ui.play.addEventListener('click', () => {
    if (!active) return;
    if (!playing && position >= active.duration) setTime(0);
    setPlaying(!playing);
});
ui.timeline.addEventListener('input', () => {
    setPlaying(false);
    setTime(Number(ui.timeline.value));
});
document.addEventListener('keydown', event => {
    if (event.code === 'Space' && event.target === document.body && !ui.play.disabled) {
        event.preventDefault();
        ui.play.click();
    }
});

let previous = performance.now();
renderer.setAnimationLoop(now => {
    const elapsed = Math.min(0.05, (now - previous) / 1000);
    previous = now;
    if (active && playing) {
        const next = position + elapsed * Number(ui.speed.value);
        if (next >= active.duration && !ui.loop.checked) {
            setTime(active.duration);
            setPlaying(false);
        } else setTime(next % active.duration);
    }
    controls.update();
    renderer.render(scene, camera);
});

try {
    const response = await fetch('/api/library');
    if (!response.ok) throw new Error('Could not load the local animation library.');
    const result = await response.json();
    library.push(...result.clips);
    bananaAvailable = result.banana;
    for (const character of [...new Set(library.map(clip => clip.character))].sort()) {
        ui.character.add(new Option(character, character));
    }
    const preferred = library.find(clip => clip.character === 'c0000' && clip.name === 'a102_316000');
    if (preferred || library.length) {
        if (preferred) ui.character.value = preferred.character;
        selectClip(preferred ?? library[0]);
    } else {
        displayLibrary();
        ui.status.textContent = 'No skeleton/animation pairs found. Check the extraction directory.';
    }
} catch (error) {
    ui.status.textContent = error.message;
}
