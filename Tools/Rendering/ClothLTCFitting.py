"""Shared offline LTC density fitter. No runtime dependency on PyTorch."""
import json
import numpy as np
import torch


def fit_ltc(starts, directions, densities, proposal_pdfs, components, iterations, device_name, verbose=True):
    device = torch.device(device_name)
    tensor = lambda data: torch.tensor(np.asarray(data), dtype=torch.float32, device=device)
    initial, L, target, q = map(tensor, (starts, directions, densities, proposal_pdfs))
    initial = initial[:, None].repeat(1, components, 1, 1)
    correction = torch.zeros_like(initial, requires_grad=True)
    if components == 2:
        with torch.no_grad():
            correction[:, 0, 0, 0] = correction[:, 0, 1, 1] = -.4
            correction[:, 1, 0, 0] = correction[:, 1, 1, 1] = .4
    logits = torch.zeros((len(starts), components), device=device, requires_grad=True)
    identity = torch.eye(3, device=device)[None, None]
    optimizer = torch.optim.Adam([correction, logits], lr=.008)
    for step in range(iterations):
        # Matrix exponential preserves invertibility and orientation. Uniform
        # scale has no effect on a spherical LTC, so remove its null direction.
        A = correction - correction.diagonal(dim1=-2, dim2=-1).sum(-1)[..., None, None] * identity / 3
        M = initial @ torch.matrix_exp(A)
        transformed = torch.einsum('bkij,bnj->bkni', torch.linalg.inv(M), L)
        length2 = transformed.square().sum(-1).clamp_min(1e-20)
        mass = .5 * (1 + M[..., 2, 2] / M[..., 2, :].norm(dim=-1))
        density = transformed[..., 2].clamp_min(0) / (
            np.pi * torch.linalg.det(M).abs()[..., None] * length2.square() * mass[..., None].clamp_min(1e-6))
        density = (density * logits.softmax(-1)[..., None]).sum(1)
        density = torch.where(L[:, :, 2] > 0, density, 0)
        # Balance-MIS L1 distance; no rectangle-specific fit or error masking.
        per_case = ((density-target).abs() / q.clamp_min(1e-20)).mean(-1)
        loss = per_case.mean() + 1e-6*A.square().mean()
        if not torch.isfinite(loss):
            raise RuntimeError('Non-finite fit; no matrices published')
        optimizer.zero_grad(); loss.backward()
        torch.nn.utils.clip_grad_norm_([correction, logits], 1)
        optimizer.step()
        if verbose and (step % 100 == 0 or step == iterations-1):
            print(json.dumps(dict(iteration=step, mean_hemisphere_l1=float(per_case.mean().detach().cpu()))), flush=True)
    with torch.no_grad():
        A = correction - correction.diagonal(dim1=-2, dim2=-1).sum(-1)[..., None, None] * identity / 3
        matrices = (initial @ torch.matrix_exp(A)).cpu().numpy().astype(float)
        weights = logits.softmax(-1).cpu().numpy().astype(float)
    return matrices, weights, float(per_case.mean().detach().cpu())
