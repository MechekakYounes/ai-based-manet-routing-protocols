#!/usr/bin/env python3
"""
Autoencoder for MANET routing-metric compression.
Input : aomdv-metrics.csv  (produced by the ns-3 AOMDV logger)
Output: encoder_weights.npz (for C++ Q-learner)
        encoder_meta.json
        autoencoder_diagnostics.png
"""

import json
import numpy as np
import pandas as pd
import matplotlib.pyplot as plt
import tensorflow as tf
from tensorflow.keras import layers, models, callbacks
from sklearn.preprocessing import MinMaxScaler
from sklearn.decomposition import PCA


SEED = 42
np.random.seed(SEED)
tf.random.set_seed(SEED)


print("[1/7] Loading CSV ...")
df = pd.read_csv("aomdv-metrics.csv")
print(f"       {len(df):,} rows × {len(df.columns)} cols")

REQUIRED = ["time","energy_frac", "link_quality", "density_norm", "hop_count"]
missing = [c for c in REQUIRED if c not in df.columns]
if missing:
    raise SystemExit(f"Missing columns: {missing}")

print("[2/7] Preparing features ...")

# Normalize hop_count into [0,1] to match the other features.
max_hops = max(int(df["hop_count"].max()), 1)
df["hop_count_n"] = df["hop_count"] / max_hops
print(f"       hop_count max = {max_hops} → normalized")

# Detect and drop constant features .
candidates = ["energy_frac", "link_quality", "density_norm", "hop_count_n"]
kept, dropped = [], []
for col in candidates:
    if df[col].std() < 1e-6:
        dropped.append({"name": col, "constant_value": float(df[col].iloc[0])})
        print(f"       DROP {col:14s} (constant {df[col].iloc[0]})")
    else:
        kept.append(col)
        print(f"       KEEP {col:14s} (mean={df[col].mean():.3f}, std={df[col].std():.3f})")

if len(kept) < 2:
    raise SystemExit("Need ≥ 2 non-constant features.")

X_raw = df[kept].values.astype(np.float32)

scaler = MinMaxScaler()
X_scaled = scaler.fit_transform(X_raw).astype(np.float32)

N_FEATURES = len(kept)
print(f"  Input dim = {N_FEATURES}")


print("[3/7] Splitting ...")
n       = len(X_scaled)
idx     = np.random.permutation(n)
n_test  = max(int(0.1 * n), 1)
n_val   = max(int(0.1 * n), 1)
n_train = n - n_val - n_test

X_train = X_scaled[idx[:n_train]]
X_val   = X_scaled[idx[n_train:n_train + n_val]]
X_test  = X_scaled[idx[n_train + n_val:]]
print(f"       train={n_train:,}  val={n_val:,}  test={n_test:,}")


LATENT_DIM = 2

inp = layers.Input(shape=(N_FEATURES,), name="input")
h   = layers.Dense(8, activation="relu", name="hidden")(inp)
z   = layers.Dense(LATENT_DIM, activation="relu", name="latent")(h)
h2  = layers.Dense(8, activation="relu", name="hidden_dec")(z)
out = layers.Dense(N_FEATURES, activation="sigmoid", name="output")(h2)

autoencoder = models.Model(inp, out, name="manet_autoencoder")
autoencoder.compile(optimizer=tf.keras.optimizers.Adam(1e-3),
                    loss="mse")
autoencoder.summary()

# Separate encoder for export / Q-learner inference.
encoder = models.Model(inp, z, name="manet_encoder")

# ─────────────────────────────────────────────────────────────────────
# 5. Training with early stopping
# ─────────────────────────────────────────────────────────────────────
print("[5/7] Training ...")
es = callbacks.EarlyStopping(monitor="val_loss", patience=15,
                             restore_best_weights=True, verbose=1)

history = autoencoder.fit(
    X_train, X_train,
    epochs=200,
    batch_size=256,
    validation_data=(X_val, X_val),
    callbacks=[es],
    verbose=2,
)

# ─────────────────────────────────────────────────────────────────────
# 6. Evaluate
# ─────────────────────────────────────────────────────────────────────
print("[6/7] Evaluating ...")
test_loss = autoencoder.evaluate(X_test, X_test, verbose=0)
print(f"       Test MSE  : {test_loss:.6f}")
print(f"       Test RMSE : {test_loss ** 0.5:.6f}")

X_recon = autoencoder.predict(X_test, verbose=0)
per_feature_mse = ((X_recon - X_test) ** 2).mean(axis=0)
print("\n       Per-feature reconstruction MSE:")
for name, mse in zip(kept, per_feature_mse):
    bar = "|" * int(mse * 1000)
    print(f"{name:14s} {mse:.6f}  {bar}")

# Latent codes for the visualisation panel
Z_test = encoder.predict(X_test, verbose=0)

# ─────────────────────────────────────────────────────────────────────
# 7. Plots
# ─────────────────────────────────────────────────────────────────────
print("[7/7] Plotting ...")
fig, axes = plt.subplots(1, 3, figsize=(16, 4.5))

# 7a. Training curve
ax = axes[0]
ax.plot(history.history["loss"], label="train")
ax.plot(history.history["val_loss"], label="val")
ax.set_yscale("log")
ax.set_xlabel("Epoch")
ax.set_ylabel("MSE (log scale)")
ax.set_title("Training curves")
ax.legend()
ax.grid(True, alpha=0.3)

# 7b. Per-feature reconstruction error
ax = axes[1]
ax.bar(range(len(kept)), per_feature_mse, color="steelblue")
ax.set_xticks(range(len(kept)))
ax.set_xticklabels(kept, rotation=30, ha="right")
ax.set_ylabel("Reconstruction MSE")
ax.set_title("Per-feature error")
ax.grid(True, axis="y", alpha=0.3)

# 7c. Latent space, colored by energy
Z_2d = PCA(n_components=2).fit_transform(Z_test)
ax = axes[2]
if "energy_frac" in kept:
    color = X_test[:, kept.index("energy_frac")]
    sc = ax.scatter(Z_2d[:, 0], Z_2d[:, 1], c=color,
                    cmap="viridis", s=4, alpha=0.6)
    plt.colorbar(sc, ax=ax, label="energy_frac")
else:
    ax.scatter(Z_2d[:, 0], Z_2d[:, 1], s=4, alpha=0.6)
ax.set_xlabel("PC 1")
ax.set_ylabel("PC 2")
ax.set_title("Latent space (colored by energy)")
ax.grid(True, alpha=0.3)

plt.tight_layout()
plt.savefig("autoencoder_diagnostics.png", dpi=150, bbox_inches="tight")
print("       Saved: autoencoder_diagnostics.png")

# ─────────────────────────────────────────────────────────────────────
# 8. Export encoder weights for C++ Q-learner
# ─────────────────────────────────────────────────────────────────────
# In C++, encoder(x) becomes:
#   x_norm = (x - scaler_min) * scaler_scale
#   h = ReLU(W1 @ x_norm + b1)
#   z = W2 @ h + b2
# (activation on the latent layer is ReLU; add it in C++)

W1, b1 = encoder.layers[1].get_weights()   # hidden: (N_FEATURES, 8), (8,)
W2, b2 = encoder.layers[2].get_weights()   # latent: (8, LATENT_DIM), (LATENT_DIM,)

np.savez("encoder_weights.npz",
         W1=W1, b1=b1, W2=W2, b2=b2,
         scaler_min=scaler.min_,
         scaler_scale=scaler.scale_)

with open("encoder_meta.json", "w") as f:
    json.dump({
        "features_kept":       kept,
        "features_dropped":    dropped,
        "n_features":          N_FEATURES,
        "latent_dim":          LATENT_DIM,
        "max_hops":            int(max_hops),
        "test_mse":            float(test_loss),
        "test_rmse":           float(test_loss ** 0.5),
        "per_feature_mse":     dict(zip(kept, per_feature_mse.tolist())),
    }, f, indent=2)

print("\n       Exported:")
print("         encoder_weights.npz   (W1, b1, W2, b2, scaler)")
print("         encoder_meta.json     (features, dims, stats)")
print("\n       Next step: load these in aomdv-rtable.cc for the Q-learner.")

# ── Export as C++ header for the routing protocol ──
def fmt_arr(a): return ", ".join(f"{float(x):.8f}f" for x in a)
def fmt_mat2d(m): return ",\n    ".join("{" + fmt_arr(row) + "}" for row in m)

# Keras get_weights: Dense kernel is (input_dim, units) → transpose for C++ (units, input_dim)
W1_T = W1.T          # (HIDDEN, N_FEATURES)
W2_T = W2.T          # (LATENT, HIDDEN)

# Latent range (for binning) — use training data, not test, to avoid leakage
Z_train = encoder.predict(X_train, verbose=0)
z_min = float(Z_train.min())
z_max = float(Z_train.max())
print(f"       Latent range: [{z_min:.3f}, {z_max:.3f}]")

with open("encoder_weights.h", "w") as f:
    f.write("// AUTO-GENERATED by autoencoder.py — DO NOT EDIT MANUALLY\n")
    f.write("#pragma once\n\n")
    f.write("namespace ns3 { namespace aomdv {\n\n")
    f.write(f"constexpr int   ENC_N_FEATURES = {N_FEATURES};\n")
    f.write(f"constexpr int   ENC_HIDDEN     = 8;\n")
    f.write(f"constexpr int   ENC_LATENT     = {LATENT_DIM};\n\n")
    f.write(f"constexpr float ENC_SCALER_MIN[ENC_N_FEATURES]   = {{ {fmt_arr(scaler.min_)} }};\n")
    f.write(f"constexpr float ENC_SCALER_SCALE[ENC_N_FEATURES] = {{ {fmt_arr(scaler.scale_)} }};\n\n")
    f.write(f"constexpr float ENC_W1[ENC_HIDDEN][ENC_N_FEATURES] = {{\n    {fmt_mat2d(W1_T)}\n}};\n")
    f.write(f"constexpr float ENC_B1[ENC_HIDDEN] = {{ {fmt_arr(b1)} }};\n\n")
    f.write(f"constexpr float ENC_W2[ENC_LATENT][ENC_HIDDEN] = {{\n    {fmt_mat2d(W2_T)}\n}};\n")
    f.write(f"constexpr float ENC_B2[ENC_LATENT] = {{ {fmt_arr(b2)} }};\n\n")
    f.write(f"constexpr float ENC_LATENT_MIN = {z_min:.6f}f;\n")
    f.write(f"constexpr float ENC_LATENT_MAX = {z_max:.6f}f;\n")
    f.write(f"constexpr int   ENC_BINS       = 5;\n\n")
    f.write("} } // namespace ns3::aomdv\n")

print("       Saved: encoder_weights.h  (for C++ integration)")